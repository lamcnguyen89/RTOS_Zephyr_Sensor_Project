/* Refresh the OLED and handle the Bonnet menu, pages, and units. */
#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <zephyr/display/cfb.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/init.h>
#include <zephyr/input/input.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/timeutil.h>
#include <zephyr/sys/util.h>

#include "app_settings.h"
#include "sensor_api.h"
#include "elevation.h"
#include "return_to_start.h"
#include "se100_GPS_Compass.h"
#include "Pimoroni_Stick_Sensor.h"
#include "walking.h"

LOG_MODULE_REGISTER(sensor_display, LOG_LEVEL_INF);

/* Four 16-pixel text rows fit in the 64-pixel panel: a title and three values. */
#define FONT_WIDTH 10
#define FONT_HEIGHT 16
#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 64
#define TEXT_COLUMNS (SCREEN_WIDTH / FONT_WIDTH)
#define COMPACT_TEXT_COLUMNS ((SCREEN_WIDTH - 2) / (FONT_WIDTH - 1))
#define REFRESH_MS 500
#define SERIAL_LOG_MS 4000
#define OLED_RETRY_MS 1000
#define METERS_PER_FOOT 0.3048
#define METERS_PER_MILE 1609.344
#define PA_PER_INHG 3386.389
#define MPS2_PER_G 9.80665
#define RAD_PER_DEG 0.017453292519943295
#define COMPASS_CAL_MS 20000
#define TILT_COMPASS_CAL_MS 30000
#define COMPASS_CAL_SAMPLE_MS 150
#define TILT_MAX_GYRO_DPS 45.0
#define RETURN_NEAR_START_M 10.0
#define ELEVATION_SAMPLE_MS 500
#define ELEVATION_GPS_MAX_HDOP 3000
#define ELEVATION_GPS_MIN_SATELLITES 6
#define WALK_SAMPLE_MS 100

#define COMPASS_ACCEL_AXES_NODE DT_PATH(zephyr_user)
#define ACCEL_AXIS(index) ((int32_t)DT_PROP_BY_IDX(COMPASS_ACCEL_AXES_NODE, compass_accel_axes, index))
#define AXIS_NUMBER(axis) ((axis) < 0 ? -(axis) : (axis))
#define ACCEL_X AXIS_NUMBER(ACCEL_AXIS(0))
#define ACCEL_Y AXIS_NUMBER(ACCEL_AXIS(1))
#define ACCEL_Z AXIS_NUMBER(ACCEL_AXIS(2))

BUILD_ASSERT(DT_PROP_LEN(COMPASS_ACCEL_AXES_NODE, compass_accel_axes) == 3 &&
	     ACCEL_X >= 1 && ACCEL_X <= 3 && ACCEL_Y >= 1 && ACCEL_Y <= 3 &&
	     ACCEL_Z >= 1 && ACCEL_Z <= 3 && ACCEL_X != ACCEL_Y &&
	     ACCEL_X != ACCEL_Z && ACCEL_Y != ACCEL_Z,
	     "Map each of the accelerometer axes to one compass axis");

static const int accel_axes[3] = {ACCEL_AXIS(0), ACCEL_AXIS(1), ACCEL_AXIS(2)};

/* Get handles for devices Zephyr creates from the board overlay. The chosen
 * display points at the OLED, and the weather node uses the BME280 driver.
 */
#define OLED_NODE DT_CHOSEN(zephyr_display)
static const struct device *const oled = DEVICE_DT_GET(OLED_NODE);
static const struct i2c_dt_spec oled_i2c = I2C_DT_SPEC_GET(OLED_NODE);
static const struct device *const weather = DEVICE_DT_GET(DT_NODELABEL(weather));

/* Keep the power-up delay that the OLED driver used to provide before
 * Zephyr initializes the BME280 on the same bus.
 */
static int wait_for_i2c_peripherals(void)
{
	k_sleep(K_TIMEOUT_ABS_MS(DT_PROP(OLED_NODE, ready_time_ms)));
	return 0;
}

SYS_INIT(wait_for_i2c_peripherals, POST_KERNEL, CONFIG_DISPLAY_INIT_PRIORITY);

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

enum compass_mode {
	COMPASS_DEGREES,
	COMPASS_RADIANS,
	COMPASS_CALIBRATE,
	/* Keep the existing mode numbers for preferences already saved in flash. */
	COMPASS_DIRECTION,
	COMPASS_DECLINATION,
	COMPASS_MODE_COUNT,
};

enum gps_position_mode {
	GPS_DECIMAL_DEGREES,
	GPS_DEGREES_MINUTES,
	GPS_MGRS,
	GPS_POSITION_MODE_COUNT,
};

static const unsigned int unit_counts[PAGE_COUNT] = {
	[WEATHER] = 2,
	[ALTITUDE] = 2,
	[LIGHT] = 2,
	[ACCEL] = ARRAY_SIZE(accel_units),
	[GYRO] = ARRAY_SIZE(gyro_units),
	[GPS_POSITION] = GPS_POSITION_MODE_COUNT,
	[GPS_MOTION] = 3,
	[COMPASS] = COMPASS_MODE_COUNT,
	[MAGNETIC_FIELD] = 2,
};

typedef char page_rows[3][COMPACT_TEXT_COLUMNS + 1];

/* Keep menu order independent of the option IDs saved in settings.bin. */
static const struct {
	enum menu_option option;
	const char *label;
} menu_items[] = {
	{MENU_OPTION_COUNT, NULL}, /* Read-only clock row. */
	{MENU_TIME, "Set Time"},
	{MENU_ENVIRONMENT, "Environment"},
	{MENU_GPS_COMPASS, "GPS/Compass"},
	{MENU_SENSOR_FUSION, "Sensor Fusion"},
	{MENU_SETTINGS, "Settings"},
	{MENU_RESET_SETTINGS, "Reset"},
};

static const struct {
	enum app_sensor sensor;
	const char *label;
} settings_items[] = {
	{APP_SENSOR_COUNT, "OLED Inv"},
	{APP_SENSOR_WEATHER, "Weather"},
	{APP_SENSOR_LIGHT, "Light"},
	{APP_SENSOR_MOTION, "Motion"},
	{APP_SENSOR_GPS, "GPS"},
	{APP_SENSOR_COMPASS, "Compass"},
	{APP_SENSOR_COUNT, "Walk Step"},
};

#define WALK_STEP_SETTING (ARRAY_SIZE(settings_items) - 1)

static const enum app_sensor page_sensors[PAGE_COUNT] = {
	[WEATHER] = APP_SENSOR_WEATHER,
	[ALTITUDE] = APP_SENSOR_WEATHER,
	[LIGHT] = APP_SENSOR_LIGHT,
	[ACCEL] = APP_SENSOR_MOTION,
	[GYRO] = APP_SENSOR_MOTION,
	[GPS_POSITION] = APP_SENSOR_GPS,
	[GPS_MOTION] = APP_SENSOR_GPS,
	[COMPASS] = APP_SENSOR_COMPASS,
	[MAGNETIC_FIELD] = APP_SENSOR_COMPASS,
};

enum tilt_units {
	TILT_DEGREES,
	TILT_RADIANS,
	TILT_CARDINAL,
	TILT_UNIT_COUNT,
};

static unsigned int fusion_unit_count(enum fusion_tool tool)
{
	return tool == FUSION_TILT_COMPASS ? TILT_UNIT_COUNT : 2;
}

enum declination_step {
	DECLINATION_IDLE,
	DECLINATION_DEGREES,
	DECLINATION_MINUTES,
};

struct navigation {
	bool menu_open;
	bool settings_open;
	bool settings_save_failed;
	bool walking_step_open;
	bool timezone_open;
	bool reset_confirm;
	bool reset_failed;
	size_t selection;
	size_t settings_selection;
	int64_t menu_opened_at;
	enum fusion_tool fusion_tool;
	enum declination_step declination_step;
	bool declination_west;
	int declination_magnitude;
};

enum compass_cal_kind {
	LEVEL_CAL,
	TILT_CAL,
	COMPASS_CAL_KIND_COUNT,
};

static struct {
	int64_t deadline;
	size_t count;
	enum compass_cal_kind kind;
	float samples[TILT_COMPASS_CAL_MS / COMPASS_CAL_SAMPLE_MS + 1][3];
	const char *result[COMPASS_CAL_KIND_COUNT];
} compass_cal;

static struct elevation elevation_session;
static int64_t next_elevation_sample;
static int elevation_pressure_error;
static struct walking_session walking;
static int64_t next_walking_sample;
static bool walking_pedometer_enabled;
static bool walking_step_save_failed;
static struct sensor_snapshot sample;
static int normal_font;
static int heading_font = -1;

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

static int init_framebuffer(void)
{
	/* Set up the RAM buffer and select the font that fits the screen layout. */
	int ret = cfb_framebuffer_init(oled);

	if (ret < 0) {
		return ret;
	}
	int text_font = -1;

	for (int i = 0; i < cfb_get_numof_fonts(oled); i++) {
		uint8_t width, height;

		ret = cfb_get_font_size(oled, i, &width, &height);
		if (ret == 0 && width == FONT_WIDTH && height == FONT_HEIGHT) {
			text_font = i;
		}
		if (ret == 0 && width == 20 && height == 32) {
			heading_font = i;
		}
	}
	if (text_font >= 0) {
		normal_font = text_font;
		return cfb_framebuffer_set_font(oled, normal_font);
	}
	cfb_framebuffer_deinit(oled);
	return -ENOENT;
}

static bool prepare_display(bool inverted)
{
	static int64_t next_probe;
	static int previous_probe_error;
	static bool init_attempted;
	static bool framebuffer_ready;

	if (init_attempted || k_uptime_get() < next_probe) {
		return framebuffer_ready;
	}

	/* Probe with an address-only write. A late OLED can be retried here
	 * before Zephyr commits the driver's one-time initialization result.
	 */
	int ret = i2c_is_ready_dt(&oled_i2c) ? i2c_write_dt(&oled_i2c, NULL, 0) : -ENODEV;

	if (ret != 0) {
		if (ret != previous_probe_error) {
			LOG_WRN("OLED at 0x%02x did not respond (%d). Retrying.", oled_i2c.addr, ret);
		}
		if (ret == -EBUSY) {
			i2c_recover_bus(oled_i2c.bus);
		}
		previous_probe_error = ret;
		next_probe = k_uptime_get() + OLED_RETRY_MS;
		return false;
	}

	init_attempted = true;
	ret = device_init(oled);
	if (ret != 0) {
		LOG_ERR("OLED controller initialization failed (%d). Readings continue on serial.",
			 ret);
		return false;
	}
	ret = init_framebuffer();
	if (ret != 0) {
		LOG_ERR("OLED framebuffer setup failed (%d). Readings continue on serial.", ret);
		return false;
	}
	if (inverted) {
		cfb_framebuffer_invert(oled);
	}
	framebuffer_ready = true;
	return true;
}

static int format_altitude(unsigned int unit, page_rows rows)
{
	double meters = sample.altitude_m;
	double reference_pa = app_altitude_reference_pa(&sample.settings);

	if (!isfinite(meters)) {
		return -ERANGE;
	}
	bool feet = unit == 0;

	snprintk(rows[0], sizeof(rows[0]), "%8.1f %s", feet ? meters / METERS_PER_FOOT : meters,
		 feet ? "ft" : "m");
	snprintk(rows[1], sizeof(rows[1]), "%s", sample.settings.altitude.reference_cpa ?
		 "Calibrated ref" : "Sea lvl ref");
	snprintk(rows[2], sizeof(rows[2]), "%8.2f hPa", reference_pa / 100.0);
	return 0;
}

static int sample_weather(void)
{
	struct sensor_value temperature, humidity, pressure;
	int ret = sensor_sample_fetch(weather);

	if (ret == 0) {
		ret = sensor_channel_get(weather, SENSOR_CHAN_PRESS, &pressure);
	}
	sample.pressure_status = ret;
	if (ret < 0) {
		return ret;
	}

	/* Zephyr reports pressure in kPa. */
	sample.pressure_pa = sensor_value_to_double(&pressure) * 1000.0;

	ret = sensor_channel_get(weather, SENSOR_CHAN_AMBIENT_TEMP, &temperature);
	if (ret == 0) {
		ret = sensor_channel_get(weather, SENSOR_CHAN_HUMIDITY, &humidity);
	}
	if (ret == 0) {
		sample.temperature_c = sensor_value_to_double(&temperature);
		sample.humidity_pct = sensor_value_to_double(&humidity);
	}
	return ret;
}

static int read_weather(enum page page, unsigned int unit, page_rows rows)
{
	if (page == ALTITUDE) {
		return sample.pressure_status < 0 ? sample.pressure_status :
			format_altitude(unit, rows);
	}
	if (sample.weather_status < 0) {
		return sample.weather_status;
	}
	double pressure_pa = sample.pressure_pa;
	double celsius = sample.temperature_c;

	if (unit == 0) {
		snprintk(rows[0], sizeof(rows[0]), "T %6.1f C", celsius);
		snprintk(rows[2], sizeof(rows[2]), "P %6.1f hPa", pressure_pa / 100.0);
	} else {
		snprintk(rows[0], sizeof(rows[0]), "T %6.1f F", celsius * 1.8 + 32.0);
		snprintk(rows[2], sizeof(rows[2]), "P %5.2f inHg", pressure_pa / PA_PER_INHG);
	}
	snprintk(rows[1], sizeof(rows[1]), "H %6.1f %%", sample.humidity_pct);
	return 0;
}

static int read_light(unsigned int unit, page_rows rows)
{
	if (sample.optical_status < 0) {
		return sample.optical_status;
	}
	const struct optical_reading reading = sample.optical;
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
	if (sample.motion_status < 0) {
		return sample.motion_status;
	}
	const struct motion_reading reading = sample.motion;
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
	if (page == GPS_POSITION && unit == GPS_DEGREES_MINUTES) {
		return "GPS Deg/Min";
	}
	if (page == GPS_POSITION && unit == GPS_MGRS) {
		return "GPS MGRS";
	}
	if (page == COMPASS && unit == COMPASS_CALIBRATE) {
		return "Compass Cal";
	}
	if (page == COMPASS && unit == COMPASS_DECLINATION) {
		return "Declination";
	}
	if (page == MAGNETIC_FIELD && unit == 1) {
		return "Field (mG)";
	}
	return title[page];
}

static void format_coordinate(char *row, size_t size, double degrees, char direction,
			      unsigned int unit)
{
	if (unit == GPS_DECIMAL_DEGREES) {
		snprintk(row, size, "%.5f %c", fabs(degrees), direction);
		return;
	}
	/* Round before splitting degrees and minutes so 60.000 carries over. */
	unsigned int total = (unsigned int)(fabs(degrees) * 60000.0 + 0.5);
	unsigned int minutes = total % 60000;
	unsigned int whole_degrees = total / 60000;

	if (whole_degrees > 180) {
		snprintk(row, size, "Invalid");
		return;
	}
	snprintk(row, size, "%u %02u.%03u %c", whole_degrees, minutes / 1000,
		 minutes % 1000, direction);
}

static void format_mgrs(double latitude, double longitude, page_rows rows)
{
	struct mgrs_coordinate grid;

	if (!mgrs_from_degrees(latitude, longitude, &grid)) {
		snprintk(rows[0], sizeof(rows[0]), "Invalid GPS");
		return;
	}
	if (grid.zone == 0) {
		snprintk(rows[0], sizeof(rows[0]), "%c %s", grid.band, grid.square);
	} else {
		snprintk(rows[0], sizeof(rows[0]), "%02u%c %s", (unsigned int)grid.zone, grid.band,
			 grid.square);
	}
	snprintk(rows[1], sizeof(rows[1]), "E %06u", grid.easting_dm);
	snprintk(rows[2], sizeof(rows[2]), "N %06u", grid.northing_dm);
}

static int read_gps(enum page page, unsigned int unit, page_rows rows)
{
	static const char *const speed_units[] = {"km/h", "mph", "kt"};
	static const double speed_scales[] = {0.0036, 0.0036 / 1.609344, 0.0036 / 1.852};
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

		if (unit == GPS_MGRS) {
			format_mgrs(lat, lon, rows);
			return 0;
		}
		snprintk(rows[0], sizeof(rows[0]), "Fix %u SV", data.info.satellites_cnt);
		format_coordinate(rows[1], sizeof(rows[1]), lat, lat < 0 ? 'S' : 'N', unit);
		format_coordinate(rows[2], sizeof(rows[2]), lon, lon < 0 ? 'W' : 'E', unit);
	} else {
		double altitude = data.nav_data.altitude / 1000.0;

		snprintk(rows[0], sizeof(rows[0]), "Alt %.0f %s",
			 unit == 0 ? altitude : altitude / METERS_PER_FOOT, unit == 0 ? "m" : "ft");
		snprintk(rows[1], sizeof(rows[1]), "%.1f %s", data.nav_data.speed * speed_scales[unit],
			 speed_units[unit]);
		snprintk(rows[2], sizeof(rows[2]), "HDOP %.1f", data.info.hdop / 1000.0);
	}
	return 0;
}


static bool sensor_disabled(const struct app_preferences *settings, enum app_sensor sensor)
{
	return (settings->disabled_sensors & BIT(sensor)) != 0;
}

static void update_barometric_altitude(const struct app_preferences *settings)
{
	sample.altitude_m = (double)NAN;
	if (!sensor_disabled(settings, APP_SENSOR_WEATHER) && sample.pressure_status == 0 &&
	    isfinite(sample.pressure_pa) && sample.pressure_pa > 0) {
		sample.altitude_m = elevation_barometric_altitude(sample.pressure_pa,
								 app_altitude_reference_pa(settings));
	}
}

static void sample_sensors(const struct app_preferences *settings,
			   int weather_status, int light_status, int motion_status)
{
	sample.sampled_ms = k_uptime_get();
	sample.weather_status = weather_status;
	sample.pressure_status = weather_status;
	sample.optical_status = light_status;
	sample.motion_status = motion_status;
	sample.compass_status = -ENODEV;

	if (!sensor_disabled(settings, APP_SENSOR_WEATHER) && weather_status == 0) {
		sample.weather_status = sample_weather();
	}
	if (!sensor_disabled(settings, APP_SENSOR_LIGHT) && light_status == 0) {
		sample.optical_status = ltr559_read(&sample.optical);
	}
	if (!sensor_disabled(settings, APP_SENSOR_MOTION) && motion_status == 0) {
		sample.motion_status = lsm6ds3tr_read(&sample.motion);
	}
	if (!sensor_disabled(settings, APP_SENSOR_COMPASS)) {
		sample.compass_status = se100_read_compass(sample.field_ut);
	}
	update_barometric_altitude(settings);
}

static int read_barometric_elevation(double *altitude_m)
{
	if (sample.pressure_status < 0) {
		return sample.pressure_status;
	}
	if (!isfinite(sample.altitude_m)) {
		return -ERANGE;
	}
	*altitude_m = sample.altitude_m;
	return 0;
}

static bool read_elevation_gps(struct elevation_gps_sample *sample)
{
	struct gnss_data data;

	if (!se100_read_gps_sample(&data, &sample->received_at_ms) ||
	    (data.info.fix_status != GNSS_FIX_STATUS_GNSS_FIX &&
	     data.info.fix_status != GNSS_FIX_STATUS_DGNSS_FIX) ||
	    data.info.satellites_cnt < ELEVATION_GPS_MIN_SATELLITES ||
	    data.info.hdop == 0 || data.info.hdop > ELEVATION_GPS_MAX_HDOP) {
		return false;
	}
	sample->altitude_m = data.nav_data.altitude / 1000.0;
	return true;
}

static void poll_elevation(const struct app_preferences *settings)
{
	if (!elevation_session.running) {
		return;
	}
	if (sensor_disabled(settings, APP_SENSOR_WEATHER)) {
		elevation_pressure_gap(&elevation_session);
		return;
	}
	int64_t now = k_uptime_get();

	if (now < next_elevation_sample) {
		return;
	}
	next_elevation_sample = now + ELEVATION_SAMPLE_MS;

	double altitude_m;

	elevation_pressure_error = read_barometric_elevation(&altitude_m);
	if (elevation_pressure_error < 0) {
		elevation_pressure_gap(&elevation_session);
		return;
	}
	struct elevation_gps_sample gps;
	bool have_gps = read_elevation_gps(&gps);

	elevation_update(&elevation_session, altitude_m, now, have_gps ? &gps : NULL);
}

static void toggle_elevation(const struct app_preferences *settings)
{
	if (elevation_session.running) {
		elevation_stop(&elevation_session);
		return;
	}
	if (sensor_disabled(settings, APP_SENSOR_WEATHER)) {
		return;
	}
	double altitude_m;

	elevation_pressure_error = read_barometric_elevation(&altitude_m);
	if (elevation_pressure_error == 0) {
		int64_t now = k_uptime_get();

		elevation_start(&elevation_session, altitude_m, now);
		next_elevation_sample = now + ELEVATION_SAMPLE_MS;
	}
}

static void suspend_walking_pedometer(void)
{
	if (walking_pedometer_enabled && lsm6ds3tr_set_pedometer(false) == 0) {
		walking_pedometer_enabled = false;
	}
	walking_motion_gap(&walking);
}

static void poll_walking(const struct app_preferences *settings, int motion_status)
{
	int64_t now = k_uptime_get();

	if ((!walking.running && !walking_pedometer_enabled) || now < next_walking_sample) {
		return;
	}
	next_walking_sample = now + WALK_SAMPLE_MS;

	if (!walking.running || motion_status < 0 || sensor_disabled(settings, APP_SENSOR_MOTION)) {
		suspend_walking_pedometer();
	} else {
		uint16_t steps;

		if (!walking_pedometer_enabled) {
			walking_pedometer_enabled = lsm6ds3tr_set_pedometer(true) == 0;
		}
		if (walking_pedometer_enabled && lsm6ds3tr_read_steps(&steps) == 0) {
			walking_step_sample(&walking, now, steps);
		} else {
			walking_motion_gap(&walking);
		}
	}
	if (!walking.running) {
		return;
	}

	struct gnss_data data;
	int64_t received_at_ms;

	if (se100_read_gps_sample(&data, &received_at_ms) && trip_fix_status(&data) == TRIP_GPS_READY) {
		walking_gps_fix(&walking, received_at_ms, data.nav_data.speed);
	} else {
		walking_gps_gap(&walking);
	}
}

static bool toggle_walking(const struct app_preferences *settings, int motion_status)
{
	if (walking.running) {
		next_walking_sample = 0;
		poll_walking(settings, motion_status);
		walking_stop(&walking);
		suspend_walking_pedometer();
		return true;
	}
	if (motion_status < 0 || sensor_disabled(settings, APP_SENSOR_MOTION)) {
		return false;
	}
	next_walking_sample = k_uptime_get();
	walking_start(&walking, settings->walking_step_cm, next_walking_sample);
	walking_step_save_failed = false;
	return true;
}

static bool adjust_walking_step(uint16_t key, struct app_preferences *settings)
{
	if (walking.running) {
		return false;
	}
	struct app_preferences updated = *settings;
	int step_cm = settings->walking_step_cm + (key == INPUT_KEY_UP ? 1 : -1);

	updated.walking_step_cm = CLAMP(step_cm, WALK_STEP_MIN_CM, WALK_STEP_MAX_CM);
	int ret = app_settings_save(&updated);

	walking_step_save_failed = ret < 0;
	if (ret == 0) {
		*settings = updated;
	} else {
		LOG_ERR("Walking step length save failed (%d)", ret);
	}
	return true;
}

static bool format_gps_time(const struct app_preferences *settings, const char *date_format,
			    page_rows rows)
{
	const struct time_preferences *preferences = &settings->time;
	struct gnss_data data;
	bool disabled = sensor_disabled(settings, APP_SENSOR_GPS);

	if (disabled || !se100_read_gps(&data) || data.info.fix_status == GNSS_FIX_STATUS_NO_FIX ||
	    data.utc.month < 1 || data.utc.month > 12 ||
	    data.utc.month_day < 1 || data.utc.month_day > 31) {
		snprintk(rows[0], sizeof(rows[0]), "%s", disabled ? "GPS Disabled" : "No GPS time");
		if (date_format != NULL) {
			snprintk(rows[1], sizeof(rows[1]), "%u-hour", preferences->twelve_hour ? 12U : 24U);
		}
		return false;
	}

	/* NMEA supplies a two-digit year. Interpret it as 2000–2099. */
	struct tm local = {
		.tm_year = 100 + data.utc.century_year,
		.tm_mon = data.utc.month - 1,
		.tm_mday = data.utc.month_day,
		.tm_hour = data.utc.hour,
		.tm_min = data.utc.minute,
		.tm_sec = data.utc.millisecond / 1000,
	};
	time_t local_seconds = timeutil_timegm64(&local) + preferences->utc_offset_minutes * 60;

	gmtime_r(&local_seconds, &local);
	strftime(rows[0], sizeof(rows[0]), preferences->twelve_hour ? "%I:%M:%S %p" : "%H:%M:%S",
		 &local);
	if (date_format != NULL) {
		strftime(rows[1], sizeof(rows[1]), date_format, &local);
	}
	return true;
}

static void format_menu_clock(const struct app_preferences *settings, int64_t elapsed,
			      char marker, char *row, size_t size)
{
	if (sensor_disabled(settings, APP_SENSOR_GPS)) {
		snprintk(row, size, "%cGPS Disabled", marker);
		return;
	}
	page_rows clock = {0};
	char text[sizeof(clock[0]) + sizeof(clock[1])];
	bool have_time = format_gps_time(settings, "%d-%b-%Y", clock);

	snprintk(text, sizeof(text), "%s%s%s", clock[0], have_time ? " " : "",
		 have_time ? clock[1] : "");
	size_t visible = MIN(size - 2, TEXT_COLUMNS - 1); /* Leave space for the marker. */
	size_t length = strlen(text);
	size_t offset = 0;

	if (length > visible) {
		size_t last = length - visible;
		/* Scroll one character per refresh and pause at both ends. */
		size_t step = (elapsed / REFRESH_MS) % (last + 5);

		offset = step > 2 ? MIN(step - 2, last) : 0;
	}
	snprintk(row, size, "%c%.*s", marker, (int)visible, text + offset);
}

static void format_timezone(const struct app_preferences *settings, page_rows rows)
{
	int offset = settings->time.utc_offset_minutes;
	unsigned int magnitude = offset < 0 ? -offset : offset;

	format_gps_time(settings, NULL, rows);
	snprintk(rows[1], sizeof(rows[1]), "UTC%c%02u:%02u", offset < 0 ? '-' : '+',
		 magnitude / 60, magnitude % 60);
	snprintk(rows[2], sizeof(rows[2]), "Center:Time");
}

static bool finish_compass_calibration(struct compass_calibration *calibration)
{
	if (compass_cal.count < 30) {
		return false;
	}

	double offset[2], radius[2];

	for (size_t axis = 0; axis < 2; axis++) {
		double low = compass_cal.samples[0][axis];
		double high = low;

		for (size_t i = 1; i < compass_cal.count; i++) {
			double sample = compass_cal.samples[i][axis];

			low = MIN(low, sample);
			high = MAX(high, sample);
		}
		offset[axis] = (high + low) / 2;
		radius[axis] = (high - low) / 2;
		if (radius[axis] < 5.0) {
			return false;
		}
	}

	/* Check that the samples span a full turn around the fitted center. */
	unsigned int sectors = 0;

	for (size_t i = 0; i < compass_cal.count; i++) {
		double x = ((double)compass_cal.samples[i][0] - offset[0]) / radius[0];
		double y = ((double)compass_cal.samples[i][1] - offset[1]) / radius[1];
		unsigned int sector = (unsigned int)((atan2(y, x) / RAD_PER_DEG + 180.0) / 45.0);

		sectors |= BIT(sector % 8);
	}
	if (sectors != BIT_MASK(8)) {
		return false;
	}
	for (size_t axis = 0; axis < 2; axis++) {
		calibration->offset[axis] = (int32_t)round(offset[axis] * 1000.0);
		calibration->radius[axis] = (int32_t)round(radius[axis] * 1000.0);
	}
	return true;
}

static void start_compass_calibration(enum compass_cal_kind kind)
{
	compass_cal.kind = kind;
	compass_cal.count = 0;
	compass_cal.deadline = k_uptime_get() + (kind == TILT_CAL ? TILT_COMPASS_CAL_MS : COMPASS_CAL_MS);
}

static void poll_compass_calibration(struct app_preferences *preferences)
{
	if (compass_cal.deadline == 0) {
		return;
	}
	enum compass_cal_kind kind = compass_cal.kind;
	const char **result = &compass_cal.result[kind];

	if (k_uptime_get() < compass_cal.deadline) {
		int ret = sample.compass_status;

		if (ret == -ENODEV) {
			*result = "No compass";
			compass_cal.deadline = 0;
		} else if (ret == 0 && compass_cal.count < ARRAY_SIZE(compass_cal.samples)) {
			for (size_t axis = 0; axis < ARRAY_SIZE(sample.field_ut); axis++) {
				compass_cal.samples[compass_cal.count][axis] = sample.field_ut[axis];
			}
			compass_cal.count++;
		}
		return;
	}

	compass_cal.deadline = 0;
	*result = "Try again";
	bool calibrated = kind == TILT_CAL ?
		tilt_compass_calibrate(compass_cal.samples, compass_cal.count,
				       &preferences->tilt_compass) :
		finish_compass_calibration(&preferences->compass);
	if (calibrated) {
		int ret = app_settings_save(preferences);

		*result = ret == 0 ? "Cal saved" : "Cal RAM only";
		if (ret < 0) {
			LOG_ERR("Compass calibration save failed (%d)", ret);
		}
	}
}

static int format_compass_calibration(enum compass_cal_kind kind, page_rows rows)
{
	int64_t remaining = compass_cal.deadline - k_uptime_get();

	if (remaining > 0 && compass_cal.kind == kind) {
		bool tilt = kind == TILT_CAL;

		snprintk(rows[0], sizeof(rows[0]), "%s", tilt ? "Tilt Cal" : "Keep level");
		snprintk(rows[1], sizeof(rows[1]), "%s", tilt ? "Rotate 3 axes" : "Turn 360 deg");
		snprintk(rows[2], sizeof(rows[2]), "%2us A:Stop",
			 (unsigned int)((remaining + 999) / 1000));
		return 0;
	}
	const char *result = compass_cal.result[kind];

	snprintk(rows[0], sizeof(rows[0]), "%s", result ? result : "Level turn");
	snprintk(rows[1], sizeof(rows[1]), "Center:start");
	return 0;
}

static void format_declination(const struct navigation *nav, int saved_minutes, page_rows rows)
{
	bool editing = nav->declination_step != DECLINATION_IDLE;
	bool west = editing ? nav->declination_west : saved_minutes < 0;
	uint16_t magnitude = editing ? nav->declination_magnitude : abs(saved_minutes);

	snprintk(rows[0], sizeof(rows[0]), "%c%03ud %02um %c", west ? '-' : '+', magnitude / 60U,
		 magnitude % 60U, west ? 'W' : 'E');
	if (!editing) {
		snprintk(rows[1], sizeof(rows[1]), "Center:Edit");
	} else if (nav->declination_step == DECLINATION_DEGREES) {
		snprintk(rows[1], sizeof(rows[1]), "Edit degrees");
		snprintk(rows[2], sizeof(rows[2]), "Center:Min");
	} else {
		snprintk(rows[1], sizeof(rows[1]), "Edit minutes");
		snprintk(rows[2], sizeof(rows[2]), "Center:Save");
	}
}

static double compass_degrees(double magnetic_radians, int16_t declination_minutes)
{
	/* East declination is positive. Wrap the result after applying it. */
	double degrees = magnetic_radians / RAD_PER_DEG + declination_minutes / 60.0;

	if (degrees < 0) {
		degrees += 360;
	}
	if (degrees >= 360) {
		degrees -= 360;
	}
	return degrees;
}

static const char *compass_direction(double degrees)
{
	static const char *const directions[] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
	unsigned int sector = (unsigned int)((degrees + 22.5) / 45.0);

	return directions[sector % ARRAY_SIZE(directions)];
}

static double level_heading(const struct app_preferences *settings)
{
	const struct compass_calibration *calibration = &settings->compass;
	double x = sample.field_ut[0];
	double y = sample.field_ut[1];

	if (sample.compass_status < 0) {
		return NAN;
	}
	if (calibration->radius[0] > 0) {
		x = (x * 1000.0 - calibration->offset[0]) / calibration->radius[0];
		y = (y * 1000.0 - calibration->offset[1]) / calibration->radius[1];
	}
	return x == 0 && y == 0 ? (double)NAN :
		compass_degrees(atan2(y, x), settings->declination_minutes);
}

static int read_compass(enum page page, unsigned int unit, struct app_preferences *preferences,
			page_rows rows, const char **large_direction)
{
	if (page == COMPASS && unit == COMPASS_CALIBRATE) {
		return format_compass_calibration(LEVEL_CAL, rows);
	}
	const double *field = sample.field_ut;
	int ret = sample.compass_status;

	if (ret == -ENODEV || ret == -ERANGE) {
		snprintk(rows[0], sizeof(rows[0]), "%s", ret == -ENODEV ? "No compass" : "Saturated");
		return 0;
	}
	if (ret < 0) {
		return ret;
	}
	if (page == MAGNETIC_FIELD) {
		for (size_t i = 0; i < ARRAY_SIZE(sample.field_ut); i++) {
			snprintk(rows[i], sizeof(rows[i]), "%c %7.1f", "XYZ"[i],
				 field[i] * (unit == 0 ? 1.0 : 10.0));
		}
		return 0;
	}

	bool calibrated = preferences->compass.radius[0] > 0;
	double angle = level_heading(preferences);

	if (!isfinite(angle)) {
		snprintk(rows[0], sizeof(rows[0]), "No heading");
	} else {
	bool corrected = preferences->declination_minutes != 0;

		if (unit == COMPASS_RADIANS) {
			snprintk(rows[0], sizeof(rows[0]), "%s %.2f rad", corrected ? "T" : "Mag",
				 angle * RAD_PER_DEG);
		} else if (unit == COMPASS_DIRECTION) {
			*large_direction = compass_direction(angle);
			snprintk(rows[0], sizeof(rows[0]), "%s", *large_direction);
		} else {
			unsigned int heading = (unsigned int)(angle + 0.5) % 360;

			snprintk(rows[0], sizeof(rows[0]), "%s %03u deg", corrected ? "True" : "Mag", heading);
		}
	}
	snprintk(rows[1], sizeof(rows[1]), "Keep level");
	if (!calibrated) {
		snprintk(rows[2], sizeof(rows[2]), "Uncalibrated");
	}
	return 0;
}

static int read_page(enum page page, unsigned int unit, struct app_preferences *preferences,
		     page_rows rows, const char **large_direction)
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
		return read_gps(page, unit, rows);
	case COMPASS:
	case MAGNETIC_FIELD:
		return read_compass(page, unit, preferences, rows, large_direction);
	default:
		return -EINVAL;
	}
}

static const char *gps_status_message(enum trip_gps_status status)
{
	static const char *const messages[] = {
		[TRIP_NO_GPS_DATA] = "No GPS data",
		[TRIP_NO_GPS_FIX] = "No GPS fix",
		[TRIP_WEAK_GPS_FIX] = "Weak GPS fix",
		[TRIP_GPS_READY] = NULL,
	};

	return messages[status];
}

static void format_fusion_distance(char *row, size_t size, const char *prefix, double meters,
				   bool imperial)
{
	double large = meters / (imperial ? METERS_PER_MILE : 1000.0);

	if (large >= 1) {
		int decimals = large < 99.99 ? 2 : (large < 999.9 ? 1 : 0);

		snprintk(row, size, "%s%.*f %s", prefix, decimals, large, imperial ? "mi" : "km");
	} else {
		snprintk(row, size, "%s%.0f %s", prefix, imperial ? meters / METERS_PER_FOOT : meters,
			 imperial ? "ft" : "m");
	}
}

static const char *format_trip(bool gps_disabled, bool imperial, page_rows rows)
{
	struct trip_stats stats = se100_read_trip();
	bool ready = stats.gps_status == TRIP_GPS_READY;

	if (!stats.started) {
		snprintk(rows[0], sizeof(rows[0]), "%s",
			 gps_disabled ? "GPS Disabled" :
			 ready ? "Center Start" : gps_status_message(stats.gps_status));
		snprintk(rows[1], sizeof(rows[1]), "%s", imperial ? "ft/mi mph" : "m/km km/h");
		return "Trip";
	}
	format_fusion_distance(rows[0], sizeof(rows[0]), "Dist ", stats.distance_m, imperial);
	const char *speed_unit = imperial ? "mph" : "km/h";
	double speed_scale = imperial ? 3600000.0 / METERS_PER_MILE : 3600.0;

	if (stats.elapsed_ms > 0) {
		snprintk(rows[1], sizeof(rows[1]), "Avg %.1f %s",
			 stats.distance_m * speed_scale / stats.elapsed_ms, speed_unit);
	} else {
		snprintk(rows[1], sizeof(rows[1]), "Avg -- %s", speed_unit);
	}
	if (stats.moving_ms > 0) {
		snprintk(rows[2], sizeof(rows[2]), "Mov %.1f %s",
			 stats.distance_m * speed_scale / stats.moving_ms, speed_unit);
	} else {
		snprintk(rows[2], sizeof(rows[2]), "Mov -- %s", speed_unit);
	}
	if (gps_disabled) {
		return "Trip GPS Off";
	}
	if (stats.running) {
		return ready ? "Trip Running" : "Trip GPS Gap";
	}
	return ready ? "Trip Stopped" : "Trip Wait GPS";
}

/* Return an OLED status message when a heading is unavailable. */
static const char *read_tilt_heading(const struct app_preferences *settings, double *angle)
{
	if (sensor_disabled(settings, APP_SENSOR_MOTION) ||
	    sensor_disabled(settings, APP_SENSOR_COMPASS)) {
		return sensor_disabled(settings, APP_SENSOR_MOTION) ? "Motion Off" : "Compass Off";
	}

	const struct motion_reading motion = sample.motion;

	if (sample.motion_status < 0) {
		return "No motion data";
	}
	double accel[3];
	double rotation_squared = 0;

	for (size_t axis = 0; axis < ARRAY_SIZE(accel); axis++) {
		int source = accel_axes[axis];

		accel[axis] = (source < 0 ? -1 : 1) * motion.accel_g[AXIS_NUMBER(source) - 1];
		rotation_squared += motion.gyro_dps[axis] * motion.gyro_dps[axis];
	}
	if (rotation_squared > TILT_MAX_GYRO_DPS * TILT_MAX_GYRO_DPS) {
		return "Hold steady";
	}

	switch (sample.compass_status) {
	case 0:
		break;
	case -ENODEV:
		return "No compass";
	case -ERANGE:
		return "Saturated";
	default:
		return "Compass error";
	}

	switch (tilt_compass_heading(accel, sample.field_ut, &settings->tilt_compass, angle)) {
	case 0:
		return NULL;
	case -ERANGE:
		return "Too steep";
	case -EAGAIN:
		return "Hold steady";
	default:
		return "No heading";
	}
}

static bool format_tilt_compass(struct app_preferences *settings,
				unsigned int unit, page_rows rows, const char **large_direction)
{
	if (compass_cal.deadline != 0) {
		format_compass_calibration(TILT_CAL, rows);
		return false;
	}

	double angle;
	const char *message = read_tilt_heading(settings, &angle);
	bool calibrated = tilt_compass_calibrated(&settings->tilt_compass);

	if (message == NULL) {
		double degrees = compass_degrees(angle, settings->declination_minutes);
		unsigned int heading = (unsigned int)(degrees + 0.5) % 360;

		const char *direction = compass_direction(degrees);
		const char *north = settings->declination_minutes != 0 ? "True" : "Mag";

		if (unit == TILT_CARDINAL) {
			snprintk(rows[0], sizeof(rows[0]), "%s %s", north, direction);
			if (calibrated) {
				*large_direction = direction;
			}
		} else {
			if (unit == TILT_RADIANS) {
				snprintk(rows[0], sizeof(rows[0]), "%.2f", degrees * RAD_PER_DEG);
			} else {
				snprintk(rows[0], sizeof(rows[0]), "%03u", heading);
			}
			snprintk(rows[1], sizeof(rows[1]), "%s %s %s", north,
				 unit == TILT_RADIANS ? "rad" : "deg", direction);
			if (calibrated) {
				return true;
			}
		}
	} else {
		snprintk(rows[0], sizeof(rows[0]), "%s", message);
	}
	const char *result = compass_cal.result[TILT_CAL];

	if (!calibrated) {
		snprintk(rows[2], sizeof(rows[2]), "%s", result ? result : "Uncal Ctr Cal");
	}
	return false;
}

static void format_return_to_start(const struct app_preferences *settings,
				   bool imperial, page_rows rows, double *arrow)
{
	snprintk(rows[1], sizeof(rows[1]), "%s", imperial ? "ft / mi" : "m / km");
	if (sensor_disabled(settings, APP_SENSOR_GPS)) {
		snprintk(rows[0], sizeof(rows[0]), "GPS Disabled");
		return;
	}
	struct return_fix fix = se100_read_return_fix();

	if (fix.gps_status != TRIP_GPS_READY) {
		snprintk(rows[0], sizeof(rows[0]), "%s", gps_status_message(fix.gps_status));
		return;
	}
	if (!return_position_valid(&fix.current)) {
		snprintk(rows[0], sizeof(rows[0]), "Invalid GPS");
		return;
	}

	snprintk(rows[2], sizeof(rows[2]), "Center Mark");
	if (!fix.has_start) {
		snprintk(rows[0], sizeof(rows[0]), "No start set");
		return;
	}

	struct return_navigation target;

	if (!return_navigation_from(&fix.current, &fix.start, &target)) {
		snprintk(rows[0], sizeof(rows[0]), "Invalid start");
		return;
	}
	format_fusion_distance(rows[0], sizeof(rows[0]), "", target.distance_m, imperial);
	if (target.distance_m <= RETURN_NEAR_START_M) {
		snprintk(rows[1], sizeof(rows[1]), "Near start");
		return;
	}
	if (!target.bearing_valid) {
		snprintk(rows[1], sizeof(rows[1]), "No bearing");
		return;
	}

	double magnetic_angle;
	const char *message = read_tilt_heading(settings, &magnetic_angle);
	unsigned int bearing = (unsigned int)(compass_degrees(target.bearing_rad, 0) + 0.5) % 360;

	snprintk(rows[1], sizeof(rows[1]), "Brg %03u", bearing);
	if (message != NULL) {
		snprintk(rows[2], sizeof(rows[2]), "%s", message);
		return;
	}

	double heading = compass_degrees(magnetic_angle, settings->declination_minutes) * RAD_PER_DEG;

	*arrow = target.bearing_rad - heading;
	if (!tilt_compass_calibrated(&settings->tilt_compass)) {
		snprintk(rows[2], sizeof(rows[2]), "Compass Uncal");
	}
}

static const char *format_elevation(const struct app_preferences *settings, bool imperial, page_rows rows)
{
	bool weather_off = sensor_disabled(settings, APP_SENSOR_WEATHER);
	const struct elevation *session = &elevation_session;
	const char *pressure_message = NULL;

	if (weather_off) {
		pressure_message = "Weather Off";
	} else if (elevation_pressure_error < 0 || !device_is_ready(weather)) {
		pressure_message = "No pressure";
	}
	if (!session->started) {
		snprintk(rows[0], sizeof(rows[0]), "%s", pressure_message ? pressure_message : "Center Start");
		if (pressure_message != NULL && !weather_off) {
			snprintk(rows[1], sizeof(rows[1]), "Center Retry");
		}
		snprintk(rows[2], sizeof(rows[2]), "%s", imperial ? "Feet" : "Meters");
		return "Elevation";
	}

	const char *unit = imperial ? "ft" : "m";
	double scale = imperial ? 1.0 / METERS_PER_FOOT : 1.0;

	snprintk(rows[0], sizeof(rows[0]), "Gain %.0f %s", session->gain_m * scale, unit);
	snprintk(rows[1], sizeof(rows[1]), "Loss %.0f %s", session->loss_m * scale, unit);
	if (session->running && (!session->has_pressure || pressure_message != NULL)) {
		snprintk(rows[2], sizeof(rows[2]), "%s", pressure_message ? pressure_message : "Wait pressure");
		return "Elev Paused";
	}
	snprintk(rows[2], sizeof(rows[2]), "Alt %.0f %s",
		 (session->barometric_m + session->gps_offset_m) * scale, unit);
	if (session->running) {
		return "Elev Running";
	}
	return elevation_pressure_error < 0 ? "Elev No Press" : "Elev Stopped";
}

static const char *format_walking(const struct app_preferences *settings, int motion_status,
				  bool imperial, page_rows rows)
{
	bool motion_off = sensor_disabled(settings, APP_SENSOR_MOTION);

	if (!walking.started) {
		const char *status = "Center Start";

		if (motion_off) {
			status = "Motion Off";
		} else if (motion_status < 0) {
			status = "No motion data";
		}
		snprintk(rows[0], sizeof(rows[0]), "%s", status);
		snprintk(rows[1], sizeof(rows[1]), "%s", imperial ? "ft / mi" : "m / km");
		return "Walking Dist";
	}

	double estimated_m = (double)walking.estimated_steps * walking.step_length_cm / 100.0;

	format_fusion_distance(rows[0], sizeof(rows[0]), "Dist ", walking.gps_distance_m + estimated_m,
			       imperial);
	snprintk(rows[1], sizeof(rows[1]), "Steps %u", walking.steps);
	if (!walking.running) {
		format_fusion_distance(rows[2], sizeof(rows[2]), "Est ", estimated_m, imperial);
		return "Walk Stopped";
	}

	if (!walking.gps_active && !walking.motion_ready) {
		snprintk(rows[2], sizeof(rows[2]), "%s", motion_off ? "Motion Off" : "No motion data");
		return "Walk Paused";
	}
	format_fusion_distance(rows[2], sizeof(rows[2]), "Est ", estimated_m, imperial);
	return walking.gps_active ? "Walk GPS" : "Walk Steps";
}

static const char *format_fusion_tool(enum fusion_tool tool, struct app_preferences *settings,
				      int motion_status, page_rows rows, double *arrow,
				      const char **large_direction, bool *large_heading)
{
	unsigned int unit = settings->fusion_units[tool];

	switch (tool) {
	case FUSION_TRIP:
		return format_trip(sensor_disabled(settings, APP_SENSOR_GPS), unit != 0, rows);
	case FUSION_TILT_COMPASS:
		*large_heading = format_tilt_compass(settings, unit, rows, large_direction);
		return "Tilt Compass";
	case FUSION_RETURN_TO_START:
		format_return_to_start(settings, unit != 0, rows, arrow);
		return "Return Start";
	case FUSION_ELEVATION:
		return format_elevation(settings, unit != 0, rows);
	case FUSION_WALKING_DISTANCE:
		return format_walking(settings, motion_status, unit != 0, rows);
	default:
		return "Sensor Fusion";
	}
}

static void format_settings(const struct navigation *nav, const struct app_preferences *settings,
			    page_rows rows)
{
	size_t visible_items = 3;
	size_t selection = nav->settings_selection;
	size_t first = selection < visible_items ? 0 : selection + 1 - visible_items;

	for (size_t i = 0; i < visible_items; i++) {
		size_t item = first + i;
		enum app_sensor sensor = settings_items[item].sensor;

		if (item == WALK_STEP_SETTING) {
			snprintk(rows[i], sizeof(rows[i]), "%cWalk Step", item == selection ? '>' : ' ');
			continue;
		}
		bool on = sensor == APP_SENSOR_COUNT ? settings->display.inverted :
			  !sensor_disabled(settings, sensor);

		snprintk(rows[i], sizeof(rows[i]), "%c%-8s %s", item == selection ? '>' : ' ',
			 settings_items[item].label, on ? "On" : "Off");
	}
}

static void flush_screen(void)
{
	static bool screen_on;
	static int previous_error;
	int ret = cfb_framebuffer_finalize(oled);

	/* The SSD1306 driver's initialization can succeed even if its display-on
	 * command fails. Check that command after the first frame and on recovery.
	 */
	if (ret == 0 && !screen_on) {
		ret = display_blanking_off(oled);
		if (ret == 0) {
			screen_on = true;
			LOG_INF("OLED frame sent and display enabled");
		}
	}
	if (ret < 0) {
		screen_on = false;
		if (ret != previous_error) {
			LOG_ERR("OLED update failed (%d). Retrying.", ret);
		}
	}
	previous_error = ret;
}

static void draw_text_row(const char *text, int16_t y)
{
	if (strlen(text) > TEXT_COLUMNS) {
		/* Fit the full Sensor Fusion menu label and its selection marker. */
		cfb_set_kerning(oled, -1);
		cfb_draw_text(oled, text, 1, y);
		cfb_set_kerning(oled, 0);
	} else {
		cfb_draw_text(oled, text, 4, y);
	}
}

static void draw_return_arrow(double angle)
{
	/* Leave eight text columns to the left and the last text row below. */
	const int center_x = 104, center_y = 32;
	double x = sin(angle), y = -cos(angle);
	struct cfb_position tip = {center_x + lround(14 * x), center_y + lround(14 * y)};
	struct cfb_position tail = {center_x - lround(13 * x), center_y - lround(13 * y)};
	struct cfb_position left = {center_x + lround(4 * x + 7 * y),
				    center_y + lround(4 * y - 7 * x)};
	struct cfb_position right = {center_x + lround(4 * x - 7 * y),
				     center_y + lround(4 * y + 7 * x)};

	cfb_draw_line(oled, &tail, &tip);
	cfb_draw_line(oled, &left, &tip);
	cfb_draw_line(oled, &right, &tip);
}

static void draw_screen(const char *heading, const char *const rows[3], double arrow)
{
	/* Clear and draw in RAM first. Inverting the title band puts dark text
	 * on a bright background. Finalize sends the completed frame over I2C.
	 */
	cfb_framebuffer_clear(oled, false);
	draw_text_row(heading, 0);
	cfb_invert_area(oled, 0, 0, SCREEN_WIDTH, FONT_HEIGHT);
	for (size_t i = 0; i < 3; i++) {
		if (rows[i] != NULL) {
			draw_text_row(rows[i], (i + 1) * FONT_HEIGHT);
		}
	}
	if (isfinite(arrow)) {
		draw_return_arrow(arrow);
	}

	flush_screen();
}

static void draw_large_direction(const char *direction, const char *status)
{
	/* The five low bits of each byte are one row of the letter, left to right. */
	static const uint8_t glyphs['W' - 'E' + 1][7] = {
		['E' - 'E'] = {0x1f, 0x10, 0x10, 0x1e, 0x10, 0x10, 0x1f},
		['N' - 'E'] = {0x11, 0x19, 0x19, 0x15, 0x13, 0x13, 0x11},
		['S' - 'E'] = {0x0f, 0x10, 0x10, 0x0e, 0x01, 0x01, 0x1e},
		['W' - 'E'] = {0x11, 0x11, 0x11, 0x15, 0x15, 0x15, 0x0a},
	};
	const unsigned int glyph_width = 5;
	const unsigned int glyph_height = ARRAY_SIZE(glyphs[0]);
	bool show_status = status[0] != '\0';
	unsigned int height = SCREEN_HEIGHT - (show_status ? FONT_HEIGHT : 0);
	unsigned int letters = direction[1] == '\0' ? 1 : 2;
	unsigned int width = (glyph_width + 1) * letters - 1;
	unsigned int scale = MIN(SCREEN_WIDTH / width, height / glyph_height);
	unsigned int left = (SCREEN_WIDTH - width * scale) / 2;
	unsigned int top = (height - glyph_height * scale) / 2;

	cfb_framebuffer_clear(oled, false);
	for (unsigned int letter = 0; letter < letters; letter++) {
		const uint8_t *glyph = glyphs[direction[letter] - 'E'];

		for (unsigned int y = 0; y < glyph_height; y++) {
			for (unsigned int x = 0; x < glyph_width; x++) {
				if ((glyph[y] & BIT(glyph_width - 1 - x)) == 0) {
					continue;
				}
				struct cfb_position start = {
					.x = left + (letter * (glyph_width + 1) + x) * scale,
					.y = top + y * scale,
				};
				struct cfb_position end = {.x = start.x + scale - 1, .y = start.y};

				for (unsigned int line = 0; line < scale; line++, start.y++, end.y++) {
					cfb_draw_line(oled, &start, &end);
				}
			}
		}
	}
	if (show_status) {
		cfb_draw_text(oled, status, 4, height);
	}
	flush_screen();
}

static void draw_large_heading(const char *value, const char *label)
{
	int width = FONT_WIDTH;
	int height = FONT_HEIGHT;

	cfb_framebuffer_clear(oled, false);
	if (heading_font >= 0 && cfb_framebuffer_set_font(oled, heading_font) == 0) {
		width = 20;
		height = 32;
	}
	cfb_draw_text(oled, value, (SCREEN_WIDTH - (int)strlen(value) * width) / 2,
		      (SCREEN_HEIGHT - FONT_HEIGHT - height) / 2);
	cfb_framebuffer_set_font(oled, normal_font);
	cfb_draw_text(oled, label, (SCREEN_WIDTH - (int)strlen(label) * FONT_WIDTH) / 2,
		      SCREEN_HEIGHT - FONT_HEIGHT);
	flush_screen();
}

static bool navigate_time(uint16_t key, struct navigation *nav, struct time_preferences *preferences)
{
	if (!nav->timezone_open) {
		switch (key) {
		case INPUT_KEY_UP:
		case INPUT_KEY_DOWN:
			preferences->twelve_hour = !preferences->twelve_hour;
			return true;
		case INPUT_KEY_LEFT:
		case INPUT_KEY_RIGHT:
			nav->timezone_open = true;
			return true;
		default:
			return false;
		}
	}

	int step;

	switch (key) {
	case INPUT_KEY_UP:
		step = TIME_ZONE_STEP_MINUTES;
		break;
	case INPUT_KEY_DOWN:
		step = -TIME_ZONE_STEP_MINUTES;
		break;
	case INPUT_KEY_RIGHT:
		step = 60;
		break;
	case INPUT_KEY_LEFT:
		step = -60;
		break;
	case INPUT_KEY_A:
	case INPUT_KEY_ENTER:
		nav->timezone_open = false;
		return true;
	default:
		return false;
	}
	preferences->utc_offset_minutes = CLAMP(preferences->utc_offset_minutes + step,
						 TIME_ZONE_MIN_MINUTES, TIME_ZONE_MAX_MINUTES);
	return true;
}

static bool edit_declination(uint16_t key, struct navigation *nav, int16_t *saved_minutes)
{
	int step = nav->declination_step == DECLINATION_DEGREES ? 60 : 1;

	switch (key) {
	case INPUT_KEY_LEFT:
	case INPUT_KEY_RIGHT:
		nav->declination_west = key == INPUT_KEY_LEFT;
		return true;
	case INPUT_KEY_UP:
	case INPUT_KEY_DOWN:
		if (key == INPUT_KEY_DOWN) {
			step = -step;
		}
		nav->declination_magnitude = CLAMP(nav->declination_magnitude + step, 0,
						   COMPASS_DECLINATION_LIMIT_MINUTES);
		return true;
	case INPUT_KEY_ENTER:
		if (nav->declination_step == DECLINATION_DEGREES) {
			nav->declination_step = DECLINATION_MINUTES;
		} else {
			*saved_minutes = nav->declination_west ? -nav->declination_magnitude :
								nav->declination_magnitude;
			nav->declination_step = DECLINATION_IDLE;
		}
		return true;
	case INPUT_KEY_A:
		nav->declination_step = DECLINATION_IDLE;
		return true;
	default:
		return false;
	}
}

static bool navigate_settings(uint16_t key, struct navigation *nav, struct app_preferences *settings,
			      bool display_ready)
{
	if (nav->walking_step_open) {
		switch (key) {
		case INPUT_KEY_UP:
		case INPUT_KEY_DOWN:
			return adjust_walking_step(key, settings);
		case INPUT_KEY_A:
		case INPUT_KEY_B:
		case INPUT_KEY_ENTER:
			nav->walking_step_open = false;
			return true;
		default:
			return false;
		}
	}
	switch (key) {
	case INPUT_KEY_A:
	case INPUT_KEY_B:
		nav->settings_open = false;
		return true;
	case INPUT_KEY_UP:
	case INPUT_KEY_DOWN:
		nav->settings_selection = (nav->settings_selection +
			(key == INPUT_KEY_UP ? ARRAY_SIZE(settings_items) - 1 : 1)) %
			ARRAY_SIZE(settings_items);
		nav->settings_save_failed = false;
		return true;
	case INPUT_KEY_ENTER: {
		if (nav->settings_selection == WALK_STEP_SETTING) {
			nav->walking_step_open = true;
			walking_step_save_failed = false;
			return true;
		}
		enum app_sensor sensor = settings_items[nav->settings_selection].sensor;
		struct app_preferences updated = *settings;

		if (sensor == APP_SENSOR_COUNT) {
			updated.display.inverted = !settings->display.inverted;
		} else {
			updated.disabled_sensors ^= BIT(sensor);
		}
		int ret = app_settings_save(&updated);

		nav->settings_save_failed = ret < 0;
		if (ret < 0) {
			LOG_ERR("Settings save failed (%d)", ret);
			return true;
		}
		if (sensor == APP_SENSOR_COUNT && display_ready) {
			cfb_framebuffer_invert(oled);
		}
		if (sensor == APP_SENSOR_GPS) {
			se100_set_gps_enabled(!sensor_disabled(&updated, APP_SENSOR_GPS));
		}
		*settings = updated;
		return true;
	}
	default:
		return false;
	}
}

static int reset_preferences(struct navigation *nav, struct app_preferences *settings,
			     bool display_ready)
{
	if (elevation_session.running && settings->altitude.reference_cpa) {
		return -EBUSY;
	}
	bool was_inverted = settings->display.inverted;
	int ret = app_settings_reset(settings);

	if (ret < 0) {
		LOG_ERR("Settings reset failed (%d)", ret);
		return ret;
	}
	if (was_inverted && display_ready) {
		cfb_framebuffer_invert(oled);
	}
	se100_set_gps_enabled(!sensor_disabled(settings, APP_SENSOR_GPS));
	compass_cal.deadline = 0;
	compass_cal.result[LEVEL_CAL] = NULL;
	compass_cal.result[TILT_CAL] = NULL;
	*nav = (struct navigation){0};
	LOG_INF("Settings reset to defaults");
	return 0;
}

static bool navigate(uint16_t key, struct navigation *nav, struct app_preferences *settings,
		     bool display_ready, int motion_status)
{
	struct display_preferences *preferences = &settings->display;

	if (nav->declination_step != DECLINATION_IDLE) {
		return edit_declination(key, nav, &settings->declination_minutes);
	}

	if (compass_cal.deadline != 0) {
		if (key == INPUT_KEY_A) {
			compass_cal.deadline = 0;
			compass_cal.result[compass_cal.kind] = "Cal canceled";
			return true;
		}
		return false;
	}
	if (nav->reset_confirm) {
		if (key == INPUT_KEY_A) {
			nav->reset_confirm = false;
			return true;
		}
		if (key != INPUT_KEY_ENTER) {
			return false;
		}
		if (reset_preferences(nav, settings, display_ready) < 0) {
			nav->reset_failed = true;
		}
		return true;
	}
	if (nav->settings_open) {
		return navigate_settings(key, nav, settings, display_ready);
	}
	if (nav->menu_open) {
		switch (key) {
		case INPUT_KEY_A:
			nav->menu_open = false;
			return true;
		case INPUT_KEY_UP:
		case INPUT_KEY_DOWN:
			nav->selection = (nav->selection +
				(key == INPUT_KEY_UP ? ARRAY_SIZE(menu_items) - 1 : 1)) %
				ARRAY_SIZE(menu_items);
			return true;
		case INPUT_KEY_ENTER: {
			enum menu_option option = menu_items[nav->selection].option;

			if (option == MENU_OPTION_COUNT) {
				return false;
			}
			if (option == MENU_SETTINGS) {
				nav->settings_open = true;
				nav->settings_selection = 0;
				nav->settings_save_failed = false;
			} else if (option == MENU_RESET_SETTINGS) {
				nav->reset_confirm = true;
				nav->reset_failed = false;
			} else {
				preferences->data_view = option;
				if (option == MENU_SENSOR_FUSION) {
					nav->fusion_tool = FUSION_TRIP;
				}
				nav->menu_open = false;
			}
			return true;
		}
		default:
			return false;
		}
	}

	if (preferences->data_view == MENU_TIME && navigate_time(key, nav, &settings->time)) {
		return true;
	}

	bool fusion_view = preferences->data_view == MENU_SENSOR_FUSION;
	bool gps_view = preferences->data_view == MENU_GPS_COMPASS;
	uint8_t *page = gps_view ? &preferences->gps_page : &preferences->environment_page;

	switch (key) {
	case INPUT_KEY_A:
	case INPUT_KEY_B:
		nav->timezone_open = false;
		nav->selection = 0;
		nav->menu_opened_at = k_uptime_get();
		if (key == INPUT_KEY_A) {
			/* Backing out of a data view leads to Environment. */
			preferences->data_view = MENU_ENVIRONMENT;
		}
		nav->menu_open = true;
		return true;
	case INPUT_KEY_LEFT:
	case INPUT_KEY_RIGHT: {
		if (fusion_view) {
			unsigned int step = key == INPUT_KEY_LEFT ? FUSION_TOOL_COUNT - 1 : 1;

			nav->fusion_tool = (nav->fusion_tool + step) % FUSION_TOOL_COUNT;
			return true;
		}
		enum page first = gps_view ? GPS_POSITION : WEATHER;
		unsigned int count = gps_view ? PAGE_COUNT - GPS_POSITION : GPS_POSITION;

		*page = first + (*page - first + (key == INPUT_KEY_LEFT ? count - 1 : 1)) % count;
		return true;
	}
	case INPUT_KEY_UP:
	case INPUT_KEY_DOWN: {
		if (fusion_view) {
			unsigned int count = fusion_unit_count(nav->fusion_tool);
			unsigned int step = key == INPUT_KEY_DOWN ? count - 1 : 1;
			uint8_t *unit = &settings->fusion_units[nav->fusion_tool];

			*unit = (*unit + step) % count;
			return true;
		}
		unsigned int count = unit_counts[*page];

		unsigned int step = key == INPUT_KEY_DOWN ? count - 1 : 1;

		preferences->units[*page] = (preferences->units[*page] + step) % count;
		return true;
	}
	case INPUT_KEY_ENTER:
		if (fusion_view) {
			if (nav->fusion_tool == FUSION_TRIP) {
				se100_toggle_trip();
				return true;
			}
			if (nav->fusion_tool == FUSION_RETURN_TO_START) {
				se100_mark_start();
				return true;
			}
			if (nav->fusion_tool == FUSION_ELEVATION) {
				toggle_elevation(settings);
				return true;
			}
			if (nav->fusion_tool == FUSION_WALKING_DISTANCE) {
				return toggle_walking(settings, motion_status);
			}
			if (nav->fusion_tool == FUSION_TILT_COMPASS &&
			    !sensor_disabled(settings, APP_SENSOR_MOTION) &&
			    !sensor_disabled(settings, APP_SENSOR_COMPASS)) {
				start_compass_calibration(TILT_CAL);
				return true;
			}
			return false;
		}
		if (sensor_disabled(settings, page_sensors[*page])) {
			return false;
		}
		if (*page == COMPASS && preferences->units[COMPASS] == COMPASS_CALIBRATE) {
			start_compass_calibration(LEVEL_CAL);
			return true;
		}
		if (*page == COMPASS && preferences->units[COMPASS] == COMPASS_DECLINATION) {
			nav->declination_step = DECLINATION_DEGREES;
			nav->declination_magnitude = abs(settings->declination_minutes);
			nav->declination_west = settings->declination_minutes < 0;
			return true;
		}
		return false;
	default:
		return false;
	}
}

/* Add application state to the sensor readings before handing a copy to the transports. */
static void publish_snapshot(const struct app_preferences *settings)
{
	sample.settings = *settings;
	sample.gps_received = se100_read_gps_sample(&sample.gps, &sample.gps_received_ms);
	sample.mgrs_valid = sample.gps_received &&
		sample.gps.info.fix_status != GNSS_FIX_STATUS_NO_FIX &&
		mgrs_from_degrees(sample.gps.nav_data.latitude / 1e9,
				  sample.gps.nav_data.longitude / 1e9, &sample.mgrs);
	sample.trip = se100_read_trip();
	sample.elevation = elevation_session;
	sample.elevation_error = elevation_pressure_error;
	sample.walking = walking;
	sample.heading_deg = level_heading(settings);
	double angle;
	const char *tilt_error = read_tilt_heading(settings, &angle);

	sample.tilt_status = tilt_error ? tilt_error : "ok";
	sample.tilt_deg = tilt_error ? (double)NAN : compass_degrees(angle, settings->declination_minutes);
	sample.calibration = compass_cal.deadline == 0 ? "idle" :
			     compass_cal.kind == TILT_CAL ? "tilt" : "level";
	sample.calibration_remaining_ms = MAX(0, compass_cal.deadline - k_uptime_get());
	sample.level_result = compass_cal.result[LEVEL_CAL] ? compass_cal.result[LEVEL_CAL] : "";
	sample.tilt_result = compass_cal.result[TILT_CAL] ? compass_cal.result[TILT_CAL] : "";

	struct return_fix fix = se100_read_return_fix();
	struct return_navigation target;

	sample.has_start = fix.has_start;
	sample.return_valid = fix.has_start && fix.gps_status == TRIP_GPS_READY &&
		return_navigation_from(&fix.current, &fix.start, &target);
	sample.return_bearing_deg = NAN;
	sample.return_arrow_deg = NAN;
	if (sample.return_valid) {
		sample.return_distance_m = target.distance_m;
		if (target.bearing_valid) {
			sample.return_bearing_deg = compass_degrees(target.bearing_rad, 0);
			if (!tilt_error && target.distance_m > RETURN_NEAR_START_M) {
				sample.return_arrow_deg = remainder(sample.return_bearing_deg -
								   sample.tilt_deg, 360.0);
			}
		}
	}
	sensor_api_publish(&sample);
}

static const char *change_preferences(const struct sensor_command *command,
				      struct app_preferences *settings, bool display_ready)
{
	struct app_preferences updated = *settings;
	int value = command->value;
	int slot = command->slot;

	switch (command->type) {
	case SENSOR_SET_ENABLED:
		if (slot < 0 || slot >= APP_SENSOR_COUNT || (value != 0 && value != 1)) {
			return "invalid_argument";
		}
		if (value == 0) {
			updated.disabled_sensors |= BIT(slot);
		} else {
			updated.disabled_sensors &= ~BIT(slot);
		}
		break;
	case SENSOR_SET_STEP:
		if (value < WALK_STEP_MIN_CM || value > WALK_STEP_MAX_CM) {
			return "invalid_argument";
		}
		if (walking.running) {
			return "walking_running";
		}
		updated.walking_step_cm = value;
		break;
	case SENSOR_SET_DECLINATION:
		if (value < -COMPASS_DECLINATION_LIMIT_MINUTES ||
		    value > COMPASS_DECLINATION_LIMIT_MINUTES) {
			return "invalid_argument";
		}
		updated.declination_minutes = value;
		break;
	case SENSOR_SET_TIME_FORMAT:
		if (value != 12 && value != 24) {
			return "invalid_argument";
		}
		updated.time.twelve_hour = value == 12;
		break;
	case SENSOR_SET_UTC_OFFSET:
		if (value < TIME_ZONE_MIN_MINUTES || value > TIME_ZONE_MAX_MINUTES ||
		    value % TIME_ZONE_STEP_MINUTES != 0) {
			return "invalid_argument";
		}
		updated.time.utc_offset_minutes = value;
		break;
	case SENSOR_SET_UNITS:
		if (slot < 0 || slot >= PAGE_COUNT || value < 0 || value >= unit_counts[slot]) {
			return "invalid_argument";
		}
		updated.display.units[slot] = value;
		break;
	case SENSOR_SET_FUSION_UNITS:
		if (slot < 0 || slot >= FUSION_TOOL_COUNT || value < 0 ||
		    value >= fusion_unit_count(slot)) {
			return "invalid_argument";
		}
		updated.fusion_units[slot] = value;
		break;
	case SENSOR_SET_INVERTED:
		if (value != 0 && value != 1) {
			return "invalid_argument";
		}
		updated.display.inverted = value;
		break;
	default:
		return "unknown_operation";
	}

	if (app_settings_save(&updated) < 0) {
		return "settings_write_failed";
	}
	if (display_ready && settings->display.inverted != updated.display.inverted) {
		cfb_framebuffer_invert(oled);
	}
	if (sensor_disabled(settings, APP_SENSOR_GPS) != sensor_disabled(&updated, APP_SENSOR_GPS)) {
		se100_set_gps_enabled(!sensor_disabled(&updated, APP_SENSOR_GPS));
	}
	*settings = updated;
	return NULL;
}

static const char *set_altitude_calibration(const struct sensor_command *command,
					    struct app_preferences *settings)
{
	if (elevation_session.running) {
		return "elevation_running";
	}
	struct app_preferences updated = *settings;

	updated.altitude = (struct altitude_calibration){0};
	if (command->type == SENSOR_ALTITUDE_CALIBRATE) {
		if (sensor_disabled(settings, APP_SENSOR_WEATHER)) {
			return "weather_disabled";
		}
		if (sample.pressure_status < 0 || !isfinite(sample.pressure_pa) ||
		    sample.pressure_pa < 1.0 || sample.pressure_pa > UINT32_MAX / 100.0) {
			return "pressure_unavailable";
		}
		if (command->value < ALTITUDE_CAL_MIN_CM || command->value > ALTITUDE_CAL_MAX_CM) {
			return "altitude_out_of_range";
		}
		uint32_t pressure = (uint32_t)round(sample.pressure_pa * 100.0);
		double reference = elevation_reference_pressure(pressure / 100.0, command->value / 100.0);

		if (!isfinite(reference) || reference < 1.0 || reference > UINT32_MAX / 100.0) {
			return "altitude_out_of_range";
		}
		updated.altitude = (struct altitude_calibration){
			.pressure_cpa = pressure,
			.reference_cpa = (uint32_t)round(reference * 100.0),
			.altitude_cm = command->value,
		};
	}
	if (app_settings_save(&updated) < 0) {
		return "settings_write_failed";
	}
	*settings = updated;
	update_barometric_altitude(settings);
	return NULL;
}

static const char *apply_command(const struct sensor_command *command, struct navigation *nav,
				 struct app_preferences *settings, bool display_ready,
				 int motion_status)
{
	switch (command->type) {
	case SENSOR_TRIP_START:
		if (sensor_disabled(settings, APP_SENSOR_GPS)) {
			return "gps_disabled";
		}
		return se100_set_trip_running(true) ? NULL : "gps_fix_required";
	case SENSOR_TRIP_STOP:
		se100_set_trip_running(false);
		return NULL;
	case SENSOR_MARK_START:
		if (sensor_disabled(settings, APP_SENSOR_GPS)) {
			return "gps_disabled";
		}
		return se100_mark_start() ? NULL : "gps_fix_required";
	case SENSOR_ALTITUDE_CALIBRATE:
	case SENSOR_ALTITUDE_RESET:
		return set_altitude_calibration(command, settings);
	case SENSOR_ELEVATION_START:
		if (sensor_disabled(settings, APP_SENSOR_WEATHER)) {
			return "weather_disabled";
		}
		if (!elevation_session.running) {
			toggle_elevation(settings);
		}
		return elevation_session.running ? NULL : "pressure_unavailable";
	case SENSOR_ELEVATION_STOP:
		elevation_stop(&elevation_session);
		return NULL;
	case SENSOR_WALK_START:
		if (!walking.running && !toggle_walking(settings, motion_status)) {
			return "motion_unavailable";
		}
		return NULL;
	case SENSOR_WALK_STOP:
		if (walking.running) {
			toggle_walking(settings, motion_status);
		}
		return NULL;
	case SENSOR_CAL_LEVEL:
	case SENSOR_CAL_TILT:
		if (compass_cal.deadline != 0) {
			return "calibration_running";
		}
		if (sensor_disabled(settings, APP_SENSOR_COMPASS) || sample.compass_status < 0) {
			return "compass_unavailable";
		}
		if (command->type == SENSOR_CAL_TILT &&
		    (motion_status < 0 || sensor_disabled(settings, APP_SENSOR_MOTION))) {
			return "motion_unavailable";
		}
		start_compass_calibration(command->type == SENSOR_CAL_TILT ? TILT_CAL : LEVEL_CAL);
		return NULL;
	case SENSOR_CAL_CANCEL:
		if (compass_cal.deadline != 0) {
			compass_cal.deadline = 0;
			compass_cal.result[compass_cal.kind] = "Cal canceled";
		}
		return NULL;
	case SENSOR_RESET_SETTINGS:
		if (command->value != 1) {
			return "confirmation_required";
		}
		if (elevation_session.running && settings->altitude.reference_cpa) {
			return "elevation_running";
		}
		if (reset_preferences(nav, settings, display_ready) < 0) {
			return "settings_write_failed";
		}
		update_barometric_altitude(settings);
		return NULL;
	default:
		return change_preferences(command, settings, display_ready);
	}
}

int main(void)
{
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
	int64_t next_log = 0;
	bool display_ready = false;
	struct navigation nav = {0};
	struct app_preferences settings;
	struct display_preferences *preferences = &settings.display;
	int settings_status = app_settings_load(&settings);

	if (settings_status < 0) {
		LOG_WRN("Could not load settings (%d)", settings_status);
	}
	for (size_t page = 0; page < PAGE_COUNT; page++) {
		if (preferences->units[page] >= unit_counts[page]) {
			preferences->units[page] = 0;
		}
	}
	for (size_t tool = 0; tool < FUSION_TOOL_COUNT; tool++) {
		if (settings.fusion_units[tool] >= fusion_unit_count(tool)) {
			settings.fusion_units[tool] = 0;
		}
	}

	se100_init();
	se100_set_gps_enabled(!sensor_disabled(&settings, APP_SENSOR_GPS));
	/* Let the first optical, motion, and compass conversions finish. */
	k_msleep(250);
	for (;;) {
		/* Set the deadline before reading and drawing so their execution
		 * time counts toward the 500 ms refresh interval.
		 */
		int refresh_ms = compass_cal.deadline != 0 ? COMPASS_CAL_SAMPLE_MS : REFRESH_MS;
		int64_t next_refresh = k_uptime_get() + refresh_ms;
		const char *heading = "Menu";
		const char *large_direction = NULL;
		bool large_heading = false;
		double return_arrow = NAN;
		page_rows rows = {0};

		se100_poll_gps();
		sample_sensors(&settings, weather_status, light_status, motion_status);
		/* Remote actions run on the same thread that owns settings and tracking. */
		struct sensor_command command;
		bool has_command = sensor_api_take_command(&command);
		const char *command_error = NULL;

		if (has_command) {
			uint8_t previous_mask = settings.disabled_sensors;

			command_error = apply_command(&command, &nav, &settings, display_ready,
						      motion_status);
			if (previous_mask != settings.disabled_sensors) {
				sample_sensors(&settings, weather_status, light_status, motion_status);
			}
		}
		poll_elevation(&settings);
		poll_walking(&settings, motion_status);
		poll_compass_calibration(&settings);
		/* Make the updated state visible before acknowledging the command. */
		publish_snapshot(&settings);
		if (has_command) {
			sensor_api_finish_command(command_error);
		}

		if (nav.reset_confirm) {
			heading = "Reset";
			snprintk(rows[0], sizeof(rows[0]), "%s", nav.reset_failed ? "Reset failed" : "Settings?");
			snprintk(rows[1], sizeof(rows[1]), "Center:erase");
			snprintk(rows[2], sizeof(rows[2]), "A:Cancel");
		} else if (nav.walking_step_open) {
			heading = "Walk Step";
			snprintk(rows[0], sizeof(rows[0]), "%u cm", (unsigned int)settings.walking_step_cm);
			snprintk(rows[1], sizeof(rows[1]), "%s", walking.running ? "Stop walk" : "Up/Down Set");
			snprintk(rows[2], sizeof(rows[2]), "%s", walking_step_save_failed ? "Save failed" : "Center Back");
		} else if (nav.settings_open) {
			heading = nav.settings_save_failed ? "Save failed" : "Settings";
			format_settings(&nav, &settings, rows);
		} else if (nav.menu_open) {
			size_t visible_items = ARRAY_SIZE(rows);
			size_t first = nav.selection < visible_items ? 0 : nav.selection + 1 - visible_items;

			for (size_t i = 0; i < visible_items; i++) {
				size_t item = first + i;
				char marker = item == nav.selection ? '>' : ' ';

				if (menu_items[item].option == MENU_OPTION_COUNT) {
					format_menu_clock(&settings, k_uptime_get() - nav.menu_opened_at,
							  marker, rows[i], sizeof(rows[i]));
				} else {
					snprintk(rows[i], sizeof(rows[i]), "%c%s", marker, menu_items[item].label);
				}
			}
		} else if (preferences->data_view == MENU_TIME) {
			if (nav.timezone_open) {
				heading = "Timezone";
				format_timezone(&settings, rows);
			} else {
				heading = "Set Time";
				format_gps_time(&settings, "%Y-%m-%d", rows);
				snprintk(rows[2], sizeof(rows[2]), "L/R:Timezone");
			}
		} else if (preferences->data_view == MENU_SENSOR_FUSION) {
			heading = format_fusion_tool(nav.fusion_tool, &settings, motion_status, rows,
						     &return_arrow, &large_direction, &large_heading);
			if (k_uptime_get() >= next_log) {
				LOG_INF("%s | %s | %s | %s", heading, rows[0], rows[1], rows[2]);
				next_log = k_uptime_get() + SERIAL_LOG_MS;
			}
		} else {
			bool gps_view = preferences->data_view == MENU_GPS_COMPASS;
			enum page page = gps_view ? preferences->gps_page : preferences->environment_page;
			unsigned int unit = preferences->units[page];
			int ret = sensor_status[page];

			heading = page_heading(page, unit);
			if (sensor_disabled(&settings, page_sensors[page])) {
				snprintk(rows[0], sizeof(rows[0]), "Sensor Off");
				ret = 0;
			} else if (page == COMPASS && unit == COMPASS_DECLINATION) {
				format_declination(&nav, settings.declination_minutes, rows);
			} else if (ret == 0) {
				ret = read_page(page, unit, &settings, rows, &large_direction);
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

		display_ready = prepare_display(preferences->inverted);

		if (display_ready && large_heading) {
			draw_large_heading(rows[0], rows[1]);
		} else if (display_ready && large_direction != NULL) {
			draw_large_direction(large_direction, rows[2]);
		} else if (display_ready) {
			const char *lines[] = {rows[0], rows[1], rows[2]};

			draw_screen(heading, lines, return_arrow);
		}

		/* Redraw immediately after a menu, page, or unit change. */
		uint16_t key;

		while (k_uptime_get() < next_refresh) {
			poll_walking(&settings, motion_status);
			int64_t deadline = walking.running ? MIN(next_refresh, next_walking_sample) :
					   next_refresh;

			if (k_msgq_get(&bonnet_presses, &key, K_TIMEOUT_ABS_MS(deadline)) != 0) {
				continue;
			}
			if (navigate(key, &nav, &settings, display_ready, motion_status)) {
				if (!nav.reset_confirm && !nav.settings_open) {
					int ret = app_settings_save(&settings);

					if (ret < 0) {
						LOG_ERR("Settings save failed (%d)", ret);
					}
				}
				next_log = 0;
				break;
			}
		}
	}
}
