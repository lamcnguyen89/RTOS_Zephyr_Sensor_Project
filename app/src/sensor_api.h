#ifndef SENSOR_API_H
#define SENSOR_API_H

#include <stddef.h>
#include <stdint.h>

#include "app_settings.h"
#include "elevation.h"
#include "Pimoroni_Stick_Sensor.h"
#include "se100_GPS_Compass.h"
#include "walking.h"

#define SENSOR_API_REQUEST_SIZE 256
#define SENSOR_API_RESPONSE_SIZE 4096
#define SENSOR_API_VERSION 1

/* Data is acquired and updated by the application thread. Adapters work on a
 * copy so a slow connection never holds the sensor lock during I/O.
 */
struct sensor_snapshot {
	int64_t sampled_ms;
	int weather_status;
	int pressure_status;
	int optical_status;
	int motion_status;
	int compass_status;
	double temperature_c;
	double humidity_pct;
	double pressure_pa;
	double altitude_m;
	struct optical_reading optical;
	struct motion_reading motion;
	double field_ut[3];
	double heading_deg;
	double tilt_deg;
	const char *tilt_status;
	bool gps_received;
	int64_t gps_received_ms;
	struct gnss_data gps;
	struct mgrs_coordinate mgrs;
	bool mgrs_valid;
	struct trip_stats trip;
	struct elevation elevation;
	int elevation_error;
	struct walking_session walking;
	bool has_start;
	bool return_valid;
	double return_distance_m;
	double return_bearing_deg;
	double return_arrow_deg;
	const char *calibration;
	const char *level_result;
	const char *tilt_result;
	int64_t calibration_remaining_ms;
	struct app_preferences settings;
};

/* Commands are executed by the same thread that handles the Bonnet keys. */
enum sensor_command_type {
	SENSOR_TRIP_START, SENSOR_TRIP_STOP, SENSOR_MARK_START,
	SENSOR_ELEVATION_START, SENSOR_ELEVATION_STOP,
	SENSOR_ALTITUDE_CALIBRATE, SENSOR_ALTITUDE_RESET,
	SENSOR_WALK_START, SENSOR_WALK_STOP,
	SENSOR_CAL_LEVEL, SENSOR_CAL_TILT, SENSOR_CAL_CANCEL,
	SENSOR_SET_ENABLED, SENSOR_SET_STEP, SENSOR_SET_DECLINATION,
	SENSOR_SET_TIME_FORMAT, SENSOR_SET_UTC_OFFSET, SENSOR_SET_UNITS,
	SENSOR_SET_FUSION_UNITS, SENSOR_SET_INVERTED, SENSOR_RESET_SETTINGS,
};

struct sensor_command {
	enum sensor_command_type type;
	int slot;
	int value;
};

void sensor_api_publish(const struct sensor_snapshot *snapshot);
/* Return false until the application has published its first sample. */
bool sensor_api_get_snapshot(struct sensor_snapshot *snapshot);
bool sensor_api_take_command(struct sensor_command *command);
void sensor_api_finish_command(const char *error);

/* Parse one writable JSON request and write one JSON reply. The adapter adds
 * its own framing, if needed. A positive return is the reply length.
 */
int sensor_api_reply(char *request, size_t length, char *reply, size_t capacity);

#endif
