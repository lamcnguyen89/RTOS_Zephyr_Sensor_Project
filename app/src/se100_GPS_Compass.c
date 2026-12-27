#include <errno.h>
#include <math.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include "se100_GPS_Compass.h"
#include "return_to_start.h"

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
static struct trip gps_trip;
static struct navigation_data start_position;
static bool has_start_position;
static int64_t gps_received_at = -GPS_DATA_TIMEOUT_MS;
static int64_t next_baud_check;
static size_t baud_index;
static bool gps_enabled;
static bool gps_connected;
static const struct device *compass;

static void on_gps_data(const struct device *dev, const struct gnss_data *data)
{
	ARG_UNUSED(dev);

	k_mutex_lock(&gps_lock, K_FOREVER);
	if (gps_enabled) {
		latest_gps = *data;
		gps_received_at = k_uptime_get();
		trip_update(&gps_trip, data, gps_received_at);
	}
	k_mutex_unlock(&gps_lock);
}

GNSS_DATA_CALLBACK_DEFINE(DEVICE_DT_GET(GPS_NODE), on_gps_data);

void se100_init(void)
{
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

/* Called by the main thread, which also owns baud-rate polling. */
void se100_set_gps_enabled(bool enabled)
{
	k_mutex_lock(&gps_lock, K_FOREVER);
	if (gps_enabled != enabled) {
		int64_t now = k_uptime_get();

		gps_enabled = enabled;
		gps_connected = false;
		gps_received_at = now - GPS_DATA_TIMEOUT_MS;
		next_baud_check = now + GPS_DATA_TIMEOUT_MS;
		trip_clear_fix(&gps_trip);
	}
	k_mutex_unlock(&gps_lock);
}

bool se100_read_gps_sample(struct gnss_data *data, int64_t *received_at_ms)
{
	k_mutex_lock(&gps_lock, K_FOREVER);
	*data = latest_gps;
	if (received_at_ms != NULL) {
		*received_at_ms = gps_received_at;
	}
	bool fresh = gps_enabled && k_uptime_get() - gps_received_at < GPS_DATA_TIMEOUT_MS;
	k_mutex_unlock(&gps_lock);
	return fresh;
}

bool se100_read_gps(struct gnss_data *data)
{
	return se100_read_gps_sample(data, NULL);
}

struct trip_stats se100_read_trip(void)
{
	k_mutex_lock(&gps_lock, K_FOREVER);
	struct trip_stats stats = trip_read(&gps_trip, k_uptime_get());

	k_mutex_unlock(&gps_lock);
	return stats;
}

static void change_trip(bool running)
{
	bool was_running = gps_trip.stats.running;

	if (running == was_running) {
		return;
	}
	trip_toggle(&gps_trip, k_uptime_get());
	if (!was_running && gps_trip.stats.running) {
		start_position = latest_gps.nav_data;
		has_start_position = return_position_valid(&start_position);
	}
}

void se100_toggle_trip(void)
{
	k_mutex_lock(&gps_lock, K_FOREVER);
	change_trip(!gps_trip.stats.running);
	k_mutex_unlock(&gps_lock);
}

bool se100_set_trip_running(bool running)
{
	k_mutex_lock(&gps_lock, K_FOREVER);
	change_trip(running);
	bool applied = gps_trip.stats.running == running;

	k_mutex_unlock(&gps_lock);
	return applied;
}

bool se100_mark_start(void)
{
	k_mutex_lock(&gps_lock, K_FOREVER);
	bool marked = trip_read(&gps_trip, k_uptime_get()).gps_status == TRIP_GPS_READY &&
		      return_position_valid(&latest_gps.nav_data);

	if (marked) {
		start_position = latest_gps.nav_data;
		has_start_position = true;
	}
	k_mutex_unlock(&gps_lock);
	return marked;
}

struct return_fix se100_read_return_fix(void)
{
	k_mutex_lock(&gps_lock, K_FOREVER);
	struct return_fix fix = {
		.gps_status = trip_read(&gps_trip, k_uptime_get()).gps_status,
		.has_start = has_start_position,
		.current = latest_gps.nav_data,
		.start = start_position,
	};

	k_mutex_unlock(&gps_lock);
	return fix;
}

void se100_poll_gps(void)
{
	struct gnss_data data;
	int64_t now = k_uptime_get();

	if (!gps_enabled || !device_is_ready(gps)) {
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

/* Convert GPS positions to MGRS using the UTM or UPS grid. */
#define WGS84_RADIUS 6378137.0
#define WGS84_FLATTENING (1.0 / 298.257223563)
#define RAD_PER_DEG 0.017453292519943295
#define GRID_SIZE 100000U
#define GRID_SIZE_DM (10U * GRID_SIZE)

static unsigned int utm_zone(double latitude, double longitude)
{
	/* Norway and Svalbard have wider or shifted zones. */
	if (latitude >= 56 && latitude < 64 && longitude >= 3 && longitude < 12) {
		return 32;
	}
	if (latitude >= 72 && longitude >= 0 && longitude < 42) {
		return 31 + 2 * (unsigned int)((longitude + 3) / 12);
	}
	return (unsigned int)(((int)floor(longitude) + 186) / 6);
}

static bool utm_grid(double latitude, double longitude, struct mgrs_coordinate *grid)
{
	static const char latitude_bands[] = "CDEFGHJKLMNPQRSTUVWX";
	static const char columns[][9] = {"ABCDEFGH", "JKLMNPQR", "STUVWXYZ"};
	static const char rows[] = "ABCDEFGHJKLMNPQRSTUV";
	unsigned int zone = utm_zone(latitude, longitude);
	double phi = latitude * RAD_PER_DEG;
	double lambda = (longitude - (6.0 * zone - 183)) * RAD_PER_DEG;
	double eccentricity = sqrt(WGS84_FLATTENING * (2 - WGS84_FLATTENING));
	double n = WGS84_FLATTENING / (2 - WGS84_FLATTENING);
	double n2 = n * n;
	double n3 = n2 * n;
	double n4 = n2 * n2;
	double n5 = n4 * n;
	double n6 = n3 * n3;

	/* Krüger's transverse Mercator series through sixth order.
	 * Karney, Transverse Mercator with an accuracy of a few nanometers, eqs. 7–14 and 35.
	 */
	double alpha[] = {
		n / 2 - 2 * n2 / 3 + 5 * n3 / 16 + 41 * n4 / 180 - 127 * n5 / 288 +
			7891 * n6 / 37800,
		13 * n2 / 48 - 3 * n3 / 5 + 557 * n4 / 1440 + 281 * n5 / 630 -
			1983433 * n6 / 1935360,
		61 * n3 / 240 - 103 * n4 / 140 + 15061 * n5 / 26880 + 167603 * n6 / 181440,
		49561 * n4 / 161280 - 179 * n5 / 168 + 6601661 * n6 / 7257600,
		34729 * n5 / 80640 - 3418889 * n6 / 1995840,
		212378941 * n6 / 319334400,
	};
	double conformal_tan = sinh(asinh(tan(phi)) - eccentricity * atanh(eccentricity * sin(phi)));
	double xi = atan2(conformal_tan, cos(lambda));
	double eta = asinh(sin(lambda) / hypot(conformal_tan, cos(lambda)));
	double north = xi;
	double east = eta;

	for (unsigned int i = 0; i < sizeof(alpha) / sizeof(alpha[0]); i++) {
		double j = 2.0 * (i + 1);

		north += alpha[i] * sin(j * xi) * cosh(j * eta);
		east += alpha[i] * cos(j * xi) * sinh(j * eta);
	}
	double scale = 0.9996 * WGS84_RADIUS / (1 + n) * (1 + n2 / 4 + n4 / 64 + n6 / 256);
	double x = 500000.0 + scale * east;
	double y = (latitude < 0 ? 10000000.0 : 0.0) + scale * north;

	if (x < GRID_SIZE || x >= 9.0 * GRID_SIZE || y < 0 || y >= 100.0 * GRID_SIZE) {
		return false;
	}
	unsigned int easting_dm = (unsigned int)(x * 10.0);
	unsigned int northing_dm = (unsigned int)(y * 10.0);
	unsigned int band = latitude >= 72 ? 19 : (unsigned int)(((int)floor(latitude) + 80) / 8);
	unsigned int row_shift = zone % 2 == 0 ? 5 : 0;

	*grid = (struct mgrs_coordinate){
		.zone = zone,
		.band = latitude_bands[band],
		.square = {columns[(zone - 1) % 3][easting_dm / GRID_SIZE_DM - 1],
			   rows[(northing_dm / GRID_SIZE_DM + row_shift) % 20]},
		.easting_dm = easting_dm % GRID_SIZE_DM,
		.northing_dm = northing_dm % GRID_SIZE_DM,
	};
	return true;
}

static bool ups_grid(double latitude, double longitude, struct mgrs_coordinate *grid)
{
	/* UPS tile lettering from NGA's Universal Grids and Grid Reference Systems. */
	static const char bands[] = "ABYZ";
	static const char columns[][13] = {"JKLPQRSTUXYZ", "ABCFGHJKLPQR", "RSTUXYZ", "ABCFGHJ"};
	static const char rows[][25] = {"ABCDEFGHJKLMNPQRSTUVWXYZ", "ABCDEFGHJKLMNP"};
	bool north = latitude > 0;
	double eccentricity = sqrt(WGS84_FLATTENING * (2 - WGS84_FLATTENING));
	double phi = fabs(latitude) * RAD_PER_DEG;
	double lambda = longitude * RAD_PER_DEG;
	double conformal = tan((90 - fabs(latitude)) * RAD_PER_DEG / 2) *
			   exp(eccentricity * atanh(eccentricity * sin(phi)));
	double scale = 2 * 0.994 * WGS84_RADIUS /
		       ((1 - WGS84_FLATTENING) * exp(eccentricity * atanh(eccentricity)));
	double radius = scale * conformal;
	/* On the axes, keep exact grid boundaries free of trig roundoff. */
	double east = longitude == 0 || longitude == -180 ? 0 : radius * sin(lambda);
	double northing_delta = fabs(longitude) == 90 ? 0 : radius * cos(lambda);
	double northing = 2000000 + (north ? -northing_delta : northing_delta);
	unsigned int easting_dm = (unsigned int)((2000000 + east) * 10.0);
	unsigned int northing_dm = (unsigned int)(northing * 10.0);
	unsigned int x = easting_dm / GRID_SIZE_DM;
	unsigned int y = northing_dm / GRID_SIZE_DM;
	unsigned int first_tile = north ? 13 : 8;

	if (x < first_tile || y < first_tile || x >= 40 - first_tile || y >= 40 - first_tile) {
		return false;
	}
	bool eastern_half = x >= 20;
	unsigned int band = (north ? 2 : 0) + eastern_half;

	*grid = (struct mgrs_coordinate){
		.band = bands[band],
		.square = {columns[band][x - (eastern_half ? 20 : first_tile)],
			   rows[north][y - first_tile]},
		.easting_dm = easting_dm % GRID_SIZE_DM,
		.northing_dm = northing_dm % GRID_SIZE_DM,
	};
	return true;
}

bool mgrs_from_degrees(double latitude, double longitude, struct mgrs_coordinate *grid)
{
	if (!isfinite(latitude) || !isfinite(longitude) || fabs(latitude) > 90 || fabs(longitude) > 180) {
		return false;
	}
	if (longitude == 180) {
		longitude = -180;
	}
	return latitude >= -80 && latitude < 84 ? utm_grid(latitude, longitude, grid) :
						   ups_grid(latitude, longitude, grid);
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
