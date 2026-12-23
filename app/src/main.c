/* Refresh the OLED and handle the Bonnet menu, pages, and units. */
#include <errno.h>
#include <math.h>
#include <zephyr/display/cfb.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/input/input.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/util.h>

#include "se100.h"
#include "stick_sensors.h"

LOG_MODULE_REGISTER(sensor_display, LOG_LEVEL_INF);

/* Four 16-pixel text rows fit in the 64-pixel panel: a title and three values. */
#define FONT_WIDTH 10
#define FONT_HEIGHT 16
#define SCREEN_WIDTH 128
#define REFRESH_MS 500
#define SERIAL_LOG_MS 4000
#define METERS_PER_FOOT 0.3048
#define PA_PER_INHG 3386.389
#define MPS2_PER_G 9.80665
#define RAD_PER_DEG 0.017453292519943295

/* Get handles for devices Zephyr creates from the board overlay. The chosen
 * display points at the OLED, and the weather node uses the BME280 driver.
 */
static const struct device *const oled = DEVICE_DT_GET(DT_CHOSEN(zephyr_display));
static const struct device *const weather = DEVICE_DT_GET(DT_NODELABEL(weather));

/* The enum order is also the order in which the screens appear. PAGE_COUNT
 * sizes tables indexed by page and tells the refresh loop when to wrap.
 */
enum page {
	WEATHER,
	ALTITUDE,
	LIGHT,
	ACCEL,
	GYRO,
	GPS_POSITION,
	GPS_MOTION,
	COMPASS,
	MAGNETIC_FIELD,
	PAGE_COUNT,
};

static const char *const title[PAGE_COUNT] = {
	[WEATHER] = "Environment",
	[ALTITUDE] = "Altitude est",
	[LIGHT] = "Light & prox",
	[GPS_POSITION] = "GPS Position",
	[GPS_MOTION] = "GPS Motion",
	[COMPASS] = "Compass",
	[MAGNETIC_FIELD] = "Field (uT)",
};

struct axis_units {
	const char *heading;
	double scale;
};

/* Motion units belong in the heading so the three rows have room for X/Y/Z.
 * The live values are in g and degrees per second before conversion.
 */
static const struct axis_units accel_units[] = {
	{"Accel (g)", 1.0},
	{"Accel(m/s2)", MPS2_PER_G},
	{"Accel(ft/s2)", MPS2_PER_G / METERS_PER_FOOT},
};

static const struct axis_units gyro_units[] = {
	{"Gyro (deg/s)", 1.0},
	{"Gyro (rad/s)", RAD_PER_DEG},
	{"Gyro (rpm)", 60.0 / 360.0},
};

static const unsigned int unit_counts[GPS_POSITION] = {
	[WEATHER] = 2,
	[ALTITUDE] = 2,
	[LIGHT] = 2,
	[ACCEL] = ARRAY_SIZE(accel_units),
	[GYRO] = ARRAY_SIZE(gyro_units),
};

/* Each value row holds up to 12 characters plus the terminating null byte. */
typedef char page_rows[3][SCREEN_WIDTH / FONT_WIDTH + 1];

enum menu_option {
	MENU_ENVIRONMENT,
	MENU_GPS_COMPASS,
	MENU_INVERT,
	MENU_OPTION_COUNT,
};

static const char *const menu_labels[MENU_OPTION_COUNT] = {
	[MENU_ENVIRONMENT] = "Environment",
	[MENU_GPS_COMPASS] = "GPS/Compass",
	[MENU_INVERT] = "Invert OLED",
};

struct navigation {
	bool menu_open;
	enum menu_option selection;
	enum menu_option data_view;
	enum page environment_page;
	enum page gps_page;
	unsigned int units[GPS_POSITION];
};

K_MSGQ_DEFINE(bonnet_presses, sizeof(uint16_t), 8, __alignof__(uint16_t));

static void bonnet_input_cb(struct input_event *event, void *user_data)
{
	ARG_UNUSED(user_data);

	/* gpio-keys debounces the switches. Use only press events, and hand
	 * them to main() so a single thread owns the framebuffer and OLED.
	 */
	if (event->type != INPUT_EV_KEY || event->value != 1) {
		return;
	}
	k_msgq_put(&bonnet_presses, &event->code, K_NO_WAIT);
}

/* Listen to the Bonnet's keys only. The ESP32 BOOT button is a separate device. */
INPUT_CALLBACK_DEFINE(DEVICE_DT_GET(DT_NODELABEL(bonnet_buttons)), bonnet_input_cb, NULL);

static int init_display(void)
{
	/* Zephyr initialized the SSD1306 before main. Set up the app's separate
	 * RAM buffer, then select the font by size so the layout fits the screen.
	 */
	if (!device_is_ready(oled)) {
		return -ENODEV;
	}
	int ret = cfb_framebuffer_init(oled);

	if (ret < 0) {
		return ret;
	}
	for (int i = 0; i < cfb_get_numof_fonts(oled); i++) {
		uint8_t width, height;

		ret = cfb_get_font_size(oled, i, &width, &height);
		if (ret == 0 && width == FONT_WIDTH && height == FONT_HEIGHT) {
			return cfb_framebuffer_set_font(oled, i);
		}
	}
	return -ENOENT;
}

static int format_altitude(double pressure_pa, unsigned int unit, page_rows rows)
{
	const double reference_pa = CONFIG_SENSOR_DISPLAY_SEA_LEVEL_PRESSURE_PA;

	/* The standard barometric height formula assumes a standard temperature
	 * profile. A negative result is possible when pressure exceeds the
	 * reference. Keep it so weather-driven changes remain visible.
	 */
	if (pressure_pa <= 0.0) {
		return -ERANGE;
	}
	double meters = 44330.0 * (1.0 - pow(pressure_pa / reference_pa, 1.0 / 5.255));
	bool feet = unit == 0;

	snprintk(rows[0], sizeof(rows[0]), "%8.1f %s", feet ? meters / METERS_PER_FOOT : meters,
		 feet ? "ft" : "m");
	snprintk(rows[1], sizeof(rows[1]), "Sea lvl ref");
	snprintk(rows[2], sizeof(rows[2]), "%8.2f hPa", reference_pa / 100.0);
	return 0;
}

static int read_weather(enum page page, unsigned int unit, page_rows rows)
{
	/* Both pages use the BME280 pressure channel. Environment adds
	 * temperature and relative humidity from the same sample.
	 */
	struct sensor_value pressure, temperature, humidity;
	int ret = sensor_sample_fetch(weather);

	if (ret < 0) {
		return ret;
	}
	ret = sensor_channel_get(weather, SENSOR_CHAN_PRESS, &pressure);
	if (ret < 0) {
		return ret;
	}
	/* Zephyr's pressure channel reports kPa. Convert to Pa as the base unit. */
	double pressure_pa = sensor_value_to_double(&pressure) * 1000.0;

	if (page == ALTITUDE) {
		return format_altitude(pressure_pa, unit, rows);
	}
	ret = sensor_channel_get(weather, SENSOR_CHAN_AMBIENT_TEMP, &temperature);
	if (ret < 0) {
		return ret;
	}
	ret = sensor_channel_get(weather, SENSOR_CHAN_HUMIDITY, &humidity);
	if (ret < 0) {
		return ret;
	}
	double celsius = sensor_value_to_double(&temperature);

	if (unit == 0) {
		snprintk(rows[0], sizeof(rows[0]), "T %6.1f C", celsius);
		snprintk(rows[2], sizeof(rows[2]), "P %6.1f hPa", pressure_pa / 100.0);
	} else {
		snprintk(rows[0], sizeof(rows[0]), "T %6.1f F", celsius * 1.8 + 32.0);
		snprintk(rows[2], sizeof(rows[2]), "P %5.2f inHg", pressure_pa / PA_PER_INHG);
	}
	snprintk(rows[1], sizeof(rows[1]), "H %6.1f %%", sensor_value_to_double(&humidity));
	return 0;
}

static int read_light(unsigned int unit, page_rows rows)
{
	struct optical_reading reading;
	int ret = ltr559_read(&reading);

	if (ret < 0) {
		return ret;
	}
	/* Validity is separate for light and proximity. A saturated proximity
	 * reading still permits displaying lux if the light channels are valid.
	 */
	if (reading.light_valid) {
		if (unit == 0) {
			snprintk(rows[0], sizeof(rows[0]), "%8.1f lx", reading.lux);
		} else {
			/* A foot-candle is one lumen per square foot. */
			snprintk(rows[0], sizeof(rows[0]), "%8.2f fc",
				 reading.lux * METERS_PER_FOOT * METERS_PER_FOOT);
		}
	} else {
		snprintk(rows[0], sizeof(rows[0]), "Lux invalid");
	}
	snprintk(rows[1], sizeof(rows[1]), "Proximity");
	if (reading.proximity_saturated) {
		snprintk(rows[2], sizeof(rows[2]), "Saturated");
	} else {
		snprintk(rows[2], sizeof(rows[2]), "%4u / 2047", (unsigned int)reading.proximity);
	}
	return 0;
}

static int read_motion(enum page page, unsigned int unit, page_rows rows)
{
	struct motion_reading reading;
	int ret = lsm6ds3tr_read(&reading);

	if (ret < 0) {
		return ret;
	}
	/* A single device supplies both sets of axes. Pick the values and
	 * precision for the current page. Its title already carries the units.
	 */
	const double *values = page == ACCEL ? reading.accel_g : reading.gyro_dps;
	double scale = (page == ACCEL ? accel_units : gyro_units)[unit].scale;

	for (size_t i = 0; i < 3; i++) {
		snprintk(rows[i], sizeof(rows[i]), "%c %7.2f", "XYZ"[i], values[i] * scale);
	}
	return 0;
}

static const char *page_heading(enum page page, unsigned int unit)
{
	if (page == ACCEL) {
		return accel_units[unit].heading;
	}
	if (page == GYRO) {
		return gyro_units[unit].heading;
	}
	return title[page];
}

static int read_gps(enum page page, page_rows rows)
{
	struct gnss_data data;

	if (!se100_read_gps(&data)) {
		snprintk(rows[0], sizeof(rows[0]), "No GPS data");
		return 0;
	}
	if (data.info.fix_status == GNSS_FIX_STATUS_NO_FIX) {
		snprintk(rows[0], sizeof(rows[0]), "No GPS fix");
		return 0;
	}
	if (page == GPS_POSITION) {
		double lat = data.nav_data.latitude / 1e9;
		double lon = data.nav_data.longitude / 1e9;

		snprintk(rows[0], sizeof(rows[0]), "Fix %u SV", data.info.satellites_cnt);
		snprintk(rows[1], sizeof(rows[1]), "%.5f %c", fabs(lat), lat < 0 ? 'S' : 'N');
		snprintk(rows[2], sizeof(rows[2]), "%.5f %c", fabs(lon), lon < 0 ? 'W' : 'E');
	} else {
		snprintk(rows[0], sizeof(rows[0]), "Alt %.0f m", data.nav_data.altitude / 1000.0);
		snprintk(rows[1], sizeof(rows[1]), "%.1f km/h", data.nav_data.speed * 0.0036);
		snprintk(rows[2], sizeof(rows[2]), "HDOP %.1f", data.info.hdop / 1000.0);
	}
	return 0;
}

static int read_compass(enum page page, page_rows rows)
{
	double field[3];
	int ret = se100_read_compass(field);

	if (ret == -ENODEV || ret == -ERANGE) {
		snprintk(rows[0], sizeof(rows[0]), "%s", ret == -ENODEV ? "No compass" : "Saturated");
		return 0;
	}
	if (ret < 0) {
		return ret;
	}
	if (page == MAGNETIC_FIELD) {
		for (size_t i = 0; i < ARRAY_SIZE(field); i++) {
			snprintk(rows[i], sizeof(rows[i]), "%c %7.1f", "XYZ"[i], field[i]);
		}
		return 0;
	}

	/* Use the sensor's own horizontal axes for an uncalibrated magnetic bearing. */
	if (field[0] == 0 && field[1] == 0) {
		snprintk(rows[0], sizeof(rows[0]), "No heading");
	} else {
		double angle = atan2(field[1], field[0]) / RAD_PER_DEG;
		unsigned int heading = (unsigned int)(angle + 360.5) % 360;

		snprintk(rows[0], sizeof(rows[0]), "Mag %03u deg", heading);
	}
	snprintk(rows[1], sizeof(rows[1]), "Keep level");
	snprintk(rows[2], sizeof(rows[2]), "Uncalibrated");
	return 0;
}

static int read_page(enum page page, unsigned int unit, page_rows rows)
{
	/* Sample the sensor used by the visible page on this refresh. */
	switch (page) {
	case WEATHER:
	case ALTITUDE:
		return read_weather(page, unit, rows);
	case LIGHT:
		return read_light(unit, rows);
	case ACCEL:
	case GYRO:
		return read_motion(page, unit, rows);
	case GPS_POSITION:
	case GPS_MOTION:
		return read_gps(page, rows);
	case COMPASS:
	case MAGNETIC_FIELD:
		return read_compass(page, rows);
	default:
		return -EINVAL;
	}
}

static void flush_screen(int *previous_error)
{
	/* Track OLED write errors separately from sensor errors. The next
	 * refresh still gets a chance to update the display.
	 */
	int ret = cfb_framebuffer_finalize(oled);

	if (ret < 0 && ret != *previous_error) {
		LOG_ERR("OLED write failed (%d)", ret);
	}
	*previous_error = ret;
}

static void draw_screen(const char *heading, const char *const rows[3], int *previous_error)
{
	/* Clear and draw in RAM first. Inverting the title band puts dark text
	 * on a bright background. Finalize sends the completed frame over I2C.
	 */
	cfb_framebuffer_clear(oled, false);
	cfb_draw_text(oled, heading, 4, 0);
	cfb_invert_area(oled, 0, 0, SCREEN_WIDTH, FONT_HEIGHT);
	for (size_t i = 0; i < 3; i++) {
		if (rows[i] != NULL) {
			cfb_draw_text(oled, rows[i], 4, (i + 1) * FONT_HEIGHT);
		}
	}

	flush_screen(previous_error);
}

static bool navigate(uint16_t key, struct navigation *nav, bool display_ready)
{
	if (nav->menu_open) {
		switch (key) {
		case INPUT_KEY_A:
			nav->menu_open = false;
			return true;
		case INPUT_KEY_UP:
		case INPUT_KEY_DOWN:
			nav->selection = (nav->selection +
				(key == INPUT_KEY_UP ? MENU_OPTION_COUNT - 1 : 1)) % MENU_OPTION_COUNT;
			return true;
		case INPUT_KEY_ENTER:
			if (nav->selection == MENU_INVERT) {
				if (display_ready) {
					cfb_framebuffer_invert(oled);
				}
			} else {
				nav->data_view = nav->selection;
				nav->menu_open = false;
			}
			return true;
		default:
			return false;
		}
	}

	switch (key) {
	case INPUT_KEY_A:
	case INPUT_KEY_B:
		nav->selection = nav->data_view;
		if (key == INPUT_KEY_A) {
			/* Backing out of a data view leads to the startup group. */
			nav->data_view = MENU_ENVIRONMENT;
		}
		nav->menu_open = true;
		return true;
	case INPUT_KEY_LEFT:
	case INPUT_KEY_RIGHT: {
		bool gps_view = nav->data_view == MENU_GPS_COMPASS;
		enum page first = gps_view ? GPS_POSITION : WEATHER;
		unsigned int count = gps_view ? PAGE_COUNT - GPS_POSITION : GPS_POSITION;
		enum page *page = gps_view ? &nav->gps_page : &nav->environment_page;

		*page = first + (*page - first + (key == INPUT_KEY_LEFT ? count - 1 : 1)) % count;
		return true;
	}
	case INPUT_KEY_UP:
	case INPUT_KEY_DOWN: {
		if (nav->data_view != MENU_ENVIRONMENT) {
			return false;
		}
		enum page page = nav->environment_page;
		unsigned int count = unit_counts[page];

		nav->units[page] = (nav->units[page] + (key == INPUT_KEY_DOWN ? count - 1 : 1)) % count;
		return true;
	}
	default:
		return false;
	}
}

int main(void)
{
	int display_status = init_display();

	if (display_status < 0) {
		LOG_ERR("OLED at 0x3c unavailable (%d). Readings will appear on serial.",
			display_status);
	}
	if (!device_is_ready(DEVICE_DT_GET(DT_NODELABEL(bonnet_buttons)))) {
		LOG_ERR("Bonnet GPIO keys unavailable");
	}

	/* Wait until 100 ms after boot so the LTR559 has time to power up.
	 * Zephyr initializes the BME280. The two register-based sensors need
	 * explicit initialization here. Environment and Altitude share the
	 * BME280 status, and Accel and Gyro share the motion sensor status.
	 */
	k_sleep(K_TIMEOUT_ABS_MS(100));
	int light_status = ltr559_init();
	int motion_status = lsm6ds3tr_init();
	int weather_status = device_is_ready(weather) ? 0 : -ENODEV;
	const int sensor_status[PAGE_COUNT] = {
		[WEATHER] = weather_status,
		[ALTITUDE] = weather_status,
		[LIGHT] = light_status,
		[ACCEL] = motion_status,
		[GYRO] = motion_status,
	};
	int previous_error[PAGE_COUNT] = {0};
	int previous_display_error = 0;
	int64_t next_log = 0;
	struct navigation nav = {
		.data_view = MENU_ENVIRONMENT,
		.environment_page = WEATHER,
		.gps_page = GPS_POSITION,
	};

	se100_init();
	/* Let the first optical, motion, and compass conversions finish. */
	k_msleep(250);
	for (;;) {
		/* Set the deadline before reading and drawing so their execution
		 * time counts toward the 500 ms refresh interval.
		 */
		int64_t next_refresh = k_uptime_get() + REFRESH_MS;
		const char *heading = "Menu";
		page_rows rows = {0};

		se100_poll_gps();
		if (nav.menu_open) {
			for (size_t i = 0; i < ARRAY_SIZE(menu_labels); i++) {
				snprintk(rows[i], sizeof(rows[i]), "%c%s",
					 i == nav.selection ? '>' : ' ', menu_labels[i]);
			}
		} else {
			bool gps_view = nav.data_view == MENU_GPS_COMPASS;
			enum page page = gps_view ? nav.gps_page : nav.environment_page;
			unsigned int unit = gps_view ? 0 : nav.units[page];
			int ret = sensor_status[page];

			heading = page_heading(page, unit);
			if (ret == 0) {
				ret = read_page(page, unit, rows);
			}
			if (ret < 0) {
				snprintk(rows[0], sizeof(rows[0]), "Sensor error");
				rows[1][0] = '\0';
				rows[2][0] = '\0';
				if (ret != previous_error[page]) {
					LOG_ERR("%s sensor failed (%d)", heading, ret);
				}
			} else if (k_uptime_get() >= next_log) {
				LOG_INF("%s | %s | %s | %s", heading, rows[0], rows[1], rows[2]);
				next_log = k_uptime_get() + SERIAL_LOG_MS;
			}
			previous_error[page] = ret;
		}

		if (display_status == 0) {
			const char *lines[] = {rows[0], rows[1], rows[2]};

			draw_screen(heading, lines, &previous_display_error);
		}

		/* Redraw immediately after a menu, page, or unit change. */
		uint16_t key;

		while (k_uptime_get() < next_refresh &&
		       k_msgq_get(&bonnet_presses, &key, K_TIMEOUT_ABS_MS(next_refresh)) == 0) {
			if (navigate(key, &nav, display_status == 0)) {
				next_log = 0;
				break;
			}
		}
	}
}
