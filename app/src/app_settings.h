#ifndef SENSOR_DISPLAY_APP_SETTINGS_H
#define SENSOR_DISPLAY_APP_SETTINGS_H

#include <stdint.h>

#include "tilt_compass.h"

/* The page and group numbers are part of the saved settings format. */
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

enum menu_option {
	MENU_ENVIRONMENT,
	MENU_GPS_COMPASS,
	MENU_SETTINGS,
	MENU_RESET_SETTINGS,
	MENU_TIME,
	MENU_SENSOR_FUSION,
	MENU_OPTION_COUNT,
};

/* The sensor numbers are bit positions in the saved settings file. */
enum app_sensor {
	APP_SENSOR_WEATHER,
	APP_SENSOR_LIGHT,
	APP_SENSOR_MOTION,
	APP_SENSOR_GPS,
	APP_SENSOR_COMPASS,
	APP_SENSOR_COUNT,
};

/* These indices are stored in settings.bin. */
enum fusion_tool {
	FUSION_TRIP,
	FUSION_TILT_COMPASS,
	FUSION_RETURN_TO_START,
	FUSION_ELEVATION,
	FUSION_WALKING_DISTANCE,
	FUSION_TOOL_COUNT,
};

#define TIME_ZONE_MIN_MINUTES (-12 * 60)
#define TIME_ZONE_MAX_MINUTES (14 * 60)
#define TIME_ZONE_STEP_MINUTES 15
#define COMPASS_DECLINATION_LIMIT_MINUTES (180 * 60)

struct display_preferences {
	uint8_t data_view;
	uint8_t environment_page;
	uint8_t gps_page;
	uint8_t units[PAGE_COUNT];
	uint8_t inverted;
};

/* X/Y calibration in thousandths of a microtesla. Zero radii mean uncalibrated. */
struct compass_calibration {
	int32_t offset[2];
	int32_t radius[2];
};

struct time_preferences {
	int16_t utc_offset_minutes;
	uint8_t twelve_hour;
};

#define ALTITUDE_CAL_MIN_CM (-2000 * 100)
#define ALTITUDE_CAL_MAX_CM (20000 * 100)

struct altitude_calibration {
	uint32_t pressure_cpa;
	uint32_t reference_cpa; /* Zero uses the default reference. */
	int32_t altitude_cm;
};

struct app_preferences {
	struct display_preferences display;
	struct compass_calibration compass;
	struct time_preferences time;
	int16_t declination_minutes; /* East is positive, West is negative. */
	uint8_t disabled_sensors;
	struct tilt_compass_calibration tilt_compass;
	uint8_t walking_step_cm;
	uint8_t fusion_units[FUSION_TOOL_COUNT];
	struct altitude_calibration altitude;
};

double app_altitude_reference_pa(const struct app_preferences *preferences);

int app_settings_load(struct app_preferences *preferences);
int app_settings_save(const struct app_preferences *preferences);
int app_settings_reset(struct app_preferences *preferences);

#endif
