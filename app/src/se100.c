#include <errno.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include "se100.h"

LOG_MODULE_REGISTER(se100, LOG_LEVEL_INF);

#define GPS_NODE DT_NODELABEL(se100_gps)
#define GPS_DATA_TIMEOUT_MS 4000

static const struct device *const gps = DEVICE_DT_GET(GPS_NODE);
static const struct device *const gps_uart = DEVICE_DT_GET(DT_BUS(GPS_NODE));
static const uint32_t gps_baud_rates[] = {
	DT_PROP(DT_BUS(GPS_NODE), current_speed), 38400, 57600, 115200, 19200,
};

static const struct compass_candidate {
	const struct device *dev;
	struct i2c_dt_spec bus;
	uint8_t id_reg;
	uint8_t id;
	const char *name;
} compass_candidates[] = {
	{DEVICE_DT_GET(DT_NODELABEL(se100_hmc)), I2C_DT_SPEC_GET(DT_NODELABEL(se100_hmc)),
	 0x0a, 'H', "HMC5983"},
	{DEVICE_DT_GET(DT_NODELABEL(se100_ist)), I2C_DT_SPEC_GET(DT_NODELABEL(se100_ist)),
	 0x00, 0x10, "IST8310"},
};

static K_MUTEX_DEFINE(gps_lock);
static struct gnss_data latest_gps;
static int64_t gps_received_at = -GPS_DATA_TIMEOUT_MS;
static int64_t next_baud_check;
static size_t baud_index;
static bool gps_connected;
static const struct device *compass;

static void on_gps_data(const struct device *dev, const struct gnss_data *data)
{
	ARG_UNUSED(dev);

	k_mutex_lock(&gps_lock, K_FOREVER);
	latest_gps = *data;
	gps_received_at = k_uptime_get();
	k_mutex_unlock(&gps_lock);
}

GNSS_DATA_CALLBACK_DEFINE(DEVICE_DT_GET(GPS_NODE), on_gps_data);

void se100_init(void)
{
	next_baud_check = k_uptime_get() + GPS_DATA_TIMEOUT_MS;
	if (!device_is_ready(gps)) {
		LOG_ERR("SE100 GPS UART unavailable");
	}

	for (size_t i = 0; i < ARRAY_SIZE(compass_candidates); i++) {
		const struct compass_candidate *candidate = &compass_candidates[i];
		uint8_t id;

		if (i2c_is_ready_dt(&candidate->bus) &&
		    i2c_reg_read_byte_dt(&candidate->bus, candidate->id_reg, &id) == 0 &&
		    id == candidate->id && device_init(candidate->dev) == 0) {
			compass = candidate->dev;
			LOG_INF("SE100 compass %s at 0x%02x", candidate->name, candidate->bus.addr);
			return;
		}
	}
	LOG_WRN("SE100 compass not detected on I2C");
}

bool se100_read_gps(struct gnss_data *data)
{
	k_mutex_lock(&gps_lock, K_FOREVER);
	*data = latest_gps;
	bool fresh = k_uptime_get() - gps_received_at < GPS_DATA_TIMEOUT_MS;
	k_mutex_unlock(&gps_lock);
	return fresh;
}

void se100_poll_gps(void)
{
	struct gnss_data data;
	int64_t now = k_uptime_get();

	if (!device_is_ready(gps)) {
		return;
	}
	if (se100_read_gps(&data)) {
		if (!gps_connected) {
			LOG_INF("SE100 GPS receiving NMEA at %u baud", gps_baud_rates[baud_index]);
			gps_connected = true;
		}
		return;
	}
	if (gps_connected) {
		LOG_WRN("SE100 GPS data stopped");
		gps_connected = false;
	}
	if (now >= next_baud_check) {
		struct uart_config config;
		size_t next = (baud_index + 1) % ARRAY_SIZE(gps_baud_rates);
		int ret = uart_config_get(gps_uart, &config);

		if (ret == 0) {
			config.baudrate = gps_baud_rates[next];
			ret = uart_configure(gps_uart, &config);
		}
		if (ret == 0) {
			baud_index = next;
		} else {
			LOG_WRN("SE100 GPS baud change failed (%d)", ret);
		}
		next_baud_check = now + GPS_DATA_TIMEOUT_MS;
	}
}

int se100_read_compass(double field_ut[3])
{
	struct sensor_value values[3];
	int ret;

	if (compass == NULL) {
		return -ENODEV;
	}
	ret = sensor_sample_fetch(compass);
	if (ret < 0) {
		return ret;
	}
	ret = sensor_channel_get(compass, SENSOR_CHAN_MAGN_XYZ, values);
	if (ret < 0) {
		return ret;
	}
	for (size_t i = 0; i < ARRAY_SIZE(values); i++) {
		double gauss = sensor_value_to_double(&values[i]);

		/* The HMC5983 reports -4096 counts on magnetic overflow. The
		 * driver's default gain converts that to about -3.76 gauss.
		 */
		if (compass == compass_candidates[0].dev && gauss < -3.0) {
			return -ERANGE;
		}
		field_ut[i] = gauss * 100.0;
	}
	return 0;
}
