#include "sensor_api.h"
#include "sensor_ble.h"

#include <inttypes.h>
#include <math.h>
#include <stdarg.h>
#include <string.h>
#include <zephyr/data/json.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

K_MUTEX_DEFINE(snapshot_lock);
K_MUTEX_DEFINE(command_lock);
K_MSGQ_DEFINE(commands, sizeof(struct sensor_command), 1, __alignof__(struct sensor_command));
K_SEM_DEFINE(command_done, 0, 1);

static struct sensor_snapshot latest;
static bool has_snapshot;
static const char *command_error;

void sensor_api_publish(const struct sensor_snapshot *snapshot)
{
	k_mutex_lock(&snapshot_lock, K_FOREVER);
	latest = *snapshot;
	has_snapshot = true;
	k_mutex_unlock(&snapshot_lock);
}

/* Hold the lock only long enough to copy. Encoding and transport I/O use that copy. */
bool sensor_api_get_snapshot(struct sensor_snapshot *snapshot)
{
	k_mutex_lock(&snapshot_lock, K_FOREVER);
	bool ready = has_snapshot;

	if (ready) {
		*snapshot = latest;
	}
	k_mutex_unlock(&snapshot_lock);
	return ready;
}

bool sensor_api_take_command(struct sensor_command *command)
{
	return k_msgq_get(&commands, command, K_NO_WAIT) == 0;
}

void sensor_api_finish_command(const char *error)
{
	command_error = error;
	k_sem_give(&command_done);
}

struct api_request {
	int32_t v;
	int32_t id;
	const char *op;
	const char *group;
	int32_t slot;
	int32_t value;
};

static const struct json_obj_descr request_fields[] = {
	JSON_OBJ_DESCR_PRIM(struct api_request, v, JSON_TOK_NUMBER),
	JSON_OBJ_DESCR_PRIM(struct api_request, id, JSON_TOK_NUMBER),
	JSON_OBJ_DESCR_PRIM(struct api_request, op, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct api_request, group, JSON_TOK_STRING),
	JSON_OBJ_DESCR_PRIM(struct api_request, slot, JSON_TOK_NUMBER),
	JSON_OBJ_DESCR_PRIM(struct api_request, value, JSON_TOK_NUMBER),
};

enum {
	REQUEST_REQUIRED = BIT(0) | BIT(1) | BIT(2),
	REQUEST_SLOT = BIT(4),
	REQUEST_VALUE = BIT(5),
};

static const struct {
	const char *name;
	enum sensor_command_type type;
	unsigned int fields;
} operations[] = {
	{"trip_start", SENSOR_TRIP_START},
	{"trip_stop", SENSOR_TRIP_STOP},
	{"mark_start", SENSOR_MARK_START},
	{"elevation_start", SENSOR_ELEVATION_START},
	{"elevation_stop", SENSOR_ELEVATION_STOP},
	{"calibrate_altitude", SENSOR_ALTITUDE_CALIBRATE, REQUEST_VALUE},
	{"reset_altitude_calibration", SENSOR_ALTITUDE_RESET},
	{"walk_start", SENSOR_WALK_START},
	{"walk_stop", SENSOR_WALK_STOP},
	{"calibrate_level", SENSOR_CAL_LEVEL},
	{"calibrate_tilt", SENSOR_CAL_TILT},
	{"cancel_calibration", SENSOR_CAL_CANCEL},
	{"set_enabled", SENSOR_SET_ENABLED, REQUEST_SLOT | REQUEST_VALUE},
	{"set_step_cm", SENSOR_SET_STEP, REQUEST_VALUE},
	{"set_declination_minutes", SENSOR_SET_DECLINATION, REQUEST_VALUE},
	{"set_clock_hours", SENSOR_SET_TIME_FORMAT, REQUEST_VALUE},
	{"set_utc_offset_minutes", SENSOR_SET_UTC_OFFSET, REQUEST_VALUE},
	{"set_units", SENSOR_SET_UNITS, REQUEST_SLOT | REQUEST_VALUE},
	{"set_fusion_units", SENSOR_SET_FUSION_UNITS, REQUEST_SLOT | REQUEST_VALUE},
	{"set_oled_inverted", SENSOR_SET_INVERTED, REQUEST_VALUE},
	{"reset_settings", SENSOR_RESET_SETTINGS, REQUEST_VALUE},
};

static const char *run_command(const struct api_request *request, uint64_t fields)
{
	for (size_t i = 0; i < ARRAY_SIZE(operations); i++) {
		if (strcmp(request->op, operations[i].name) != 0) {
			continue;
		}
		if ((fields & operations[i].fields) != operations[i].fields) {
			return "invalid_argument";
		}
		struct sensor_command command = {
			.type = operations[i].type,
			.slot = request->slot,
			.value = request->value,
		};

		/* One command owns the queue and its completion signal across all transports. */
		k_mutex_lock(&command_lock, K_FOREVER);
		k_msgq_put(&commands, &command, K_FOREVER);
		k_sem_take(&command_done, K_FOREVER);
		const char *error = command_error;

		k_mutex_unlock(&command_lock);
		return error;
	}
	return "unknown_operation";
}

struct json_writer {
	char *buffer;
	size_t capacity;
	size_t used;
	bool overflow;
};

static void append(struct json_writer *writer, const char *format, ...)
{
	if (writer->overflow) {
		return;
	}

	va_list args;

	va_start(args, format);
	int len = vsnprintk(writer->buffer + writer->used, writer->capacity - writer->used,
			    format, args);
	va_end(args);
	if (len < 0 || (size_t)len >= writer->capacity - writer->used) {
		writer->overflow = true;
		return;
	}
	writer->used += len;
}

static const char *boolean(bool value)
{
	return value ? "true" : "false";
}

static void number(struct json_writer *writer, double value, int precision)
{
	if (isfinite(value)) {
		append(writer, "%.*f", precision, value);
	} else {
		append(writer, "null");
	}
}

static void vector(struct json_writer *writer, const double v[3])
{
	append(writer, "[");
	number(writer, v[0], 4);
	append(writer, ",");
	number(writer, v[1], 4);
	append(writer, ",");
	number(writer, v[2], 4);
	append(writer, "]");
}

static bool begin_sensor(struct json_writer *writer, const struct sensor_snapshot *s,
			 const char *name, enum app_sensor sensor, int status)
{
	const char *state = "ok";

	if ((s->settings.disabled_sensors & BIT(sensor)) != 0) {
		state = "disabled";
	} else if (status == -ENODEV) {
		state = "unavailable";
	} else if (status == -ERANGE && sensor == APP_SENSOR_COMPASS) {
		state = "saturated";
	} else if (status < 0) {
		state = "error";
	}

	append(writer, "\"%s\":{\"status\":\"%s\"", name, state);
	return (s->settings.disabled_sensors & BIT(sensor)) == 0 && status == 0;
}

static void write_environment(struct json_writer *writer, const struct sensor_snapshot *s)
{
	if (begin_sensor(writer, s, "weather", APP_SENSOR_WEATHER, s->weather_status)) {
		append(writer, ",\"temperature_c\":");
		number(writer, s->temperature_c, 3);
		append(writer, ",\"humidity_pct\":");
		number(writer, s->humidity_pct, 3);
	}
	if (!(s->settings.disabled_sensors & BIT(APP_SENSOR_WEATHER)) &&
	    s->pressure_status == 0) {
		append(writer, ",\"pressure_pa\":");
		number(writer, s->pressure_pa, 2);
		append(writer, ",\"altitude_m\":");
		number(writer, s->altitude_m, 3);
		append(writer, ",\"reference_pa\":%.2f", app_altitude_reference_pa(&s->settings));
	}
	append(writer, "},");

	if (begin_sensor(writer, s, "light", APP_SENSOR_LIGHT, s->optical_status)) {
		append(writer, ",\"lux\":");
		number(writer, s->optical.light_valid ? s->optical.lux : (double)NAN, 3);
		append(writer, ",\"proximity\":%u,\"saturated\":%s", s->optical.proximity,
		       boolean(s->optical.proximity_saturated));
	}
	append(writer, "},");

	if (begin_sensor(writer, s, "motion", APP_SENSOR_MOTION, s->motion_status)) {
		append(writer, ",\"accel_g\":");
		vector(writer, s->motion.accel_g);
		append(writer, ",\"gyro_dps\":");
		vector(writer, s->motion.gyro_dps);
	}
	append(writer, "}");
}

static const char *fix_status(enum trip_gps_status status)
{
	switch (status) {
	case TRIP_GPS_READY: return "ready";
	case TRIP_WEAK_GPS_FIX: return "weak_fix";
	case TRIP_NO_GPS_FIX: return "no_fix";
	default: return "no_data";
	}
}

static void write_gps(struct json_writer *writer, const struct sensor_snapshot *s)
{
	const struct gnss_data *gps = &s->gps;
	const char *state = "no_data";

	if ((s->settings.disabled_sensors & BIT(APP_SENSOR_GPS)) != 0) {
		state = "disabled";
	} else if (s->gps_received) {
		state = gps->info.fix_status == GNSS_FIX_STATUS_NO_FIX ? "no_fix" : "fix";
	}
	append(writer, "\"gps\":{\"status\":\"%s\",\"received\":%s", state,
	       boolean(s->gps_received));
	if (s->gps_received) {
		append(writer, ",\"age_ms\":%" PRId64 ",\"satellites\":%u,\"hdop\":%.3f",
		       MAX(0, s->sampled_ms - s->gps_received_ms),
		       gps->info.satellites_cnt, gps->info.hdop / 1000.0);
	}
	if (s->gps_received && gps->info.fix_status != GNSS_FIX_STATUS_NO_FIX) {
		append(writer, ",\"latitude_deg\":%.9f,\"longitude_deg\":%.9f"
		       ",\"altitude_m\":%.3f,\"speed_mps\":%.3f",
		       gps->nav_data.latitude / 1e9, gps->nav_data.longitude / 1e9,
		       gps->nav_data.altitude / 1000.0, gps->nav_data.speed / 1000.0);
		if (s->mgrs_valid) {
			append(writer, ",\"mgrs\":{\"zone\":%u,\"band\":\"%c\",\"square\":\"%s\""
			       ",\"easting_dm\":%u,\"northing_dm\":%u}", s->mgrs.zone, s->mgrs.band,
			       s->mgrs.square, s->mgrs.easting_dm, s->mgrs.northing_dm);
		}
		if (gps->utc.month >= 1 && gps->utc.month <= 12 &&
		    gps->utc.month_day >= 1 && gps->utc.month_day <= 31) {
			append(writer, ",\"utc\":\"%04u-%02u-%02uT%02u:%02u:%02uZ\"",
			       2000U + gps->utc.century_year, gps->utc.month, gps->utc.month_day,
			       gps->utc.hour, gps->utc.minute, gps->utc.millisecond / 1000U);
		}
	}
	append(writer, "},");
	if (begin_sensor(writer, s, "compass", APP_SENSOR_COMPASS, s->compass_status)) {
		append(writer, ",\"field_ut\":");
		vector(writer, s->field_ut);
		append(writer, ",\"heading_deg\":");
		number(writer, s->heading_deg, 3);
		append(writer, ",\"level_calibrated\":%s,\"true_north\":%s",
		       boolean(s->settings.compass.radius[0] > 0),
		       boolean(s->settings.declination_minutes != 0));
	}
	append(writer, "},\"tilt\":{\"status\":\"%s\",\"heading_deg\":", s->tilt_status);
	number(writer, s->tilt_deg, 3);
	append(writer, ",\"calibrated\":%s},\"calibration\":{\"state\":\"%s\",\"remaining_ms\":%"
	       PRId64 ",\"level_result\":\"%s\",\"tilt_result\":\"%s\"}",
	       boolean(tilt_compass_calibrated(&s->settings.tilt_compass)), s->calibration,
	       s->calibration_remaining_ms, s->level_result, s->tilt_result);
}

static void write_tools(struct json_writer *writer, const struct sensor_snapshot *s)
{
	const struct trip_stats *trip = &s->trip;
	const struct elevation *elevation = &s->elevation;
	const struct walking_session *walk = &s->walking;
	double estimated_m = (double)walk->estimated_steps * walk->step_length_cm / 100.0;

	append(writer, "\"trip\":{\"started\":%s,\"running\":%s,\"gps\":\"%s\","
	       "\"distance_m\":%.3f,\"elapsed_ms\":%" PRId64 ",\"moving_ms\":%" PRId64,
	       boolean(trip->started), boolean(trip->running), fix_status(trip->gps_status),
	       trip->distance_m, trip->elapsed_ms, trip->moving_ms);
	append(writer, ",\"average_mps\":");
	number(writer, trip->elapsed_ms > 0 ? trip->distance_m * 1000 / trip->elapsed_ms : (double)NAN, 4);
	append(writer, ",\"moving_average_mps\":");
	number(writer, trip->moving_ms > 0 ? trip->distance_m * 1000 / trip->moving_ms : (double)NAN, 4);
	append(writer, "},\"elevation\":{\"started\":%s,\"running\":%s,\"pressure_ready\":%s,"
	       "\"gps_referenced\":%s,\"gain_m\":%.3f,\"loss_m\":%.3f,\"altitude_m\":",
	       boolean(elevation->started), boolean(elevation->running),
	       boolean(elevation->has_pressure && s->elevation_error == 0 &&
		       !(s->settings.disabled_sensors & BIT(APP_SENSOR_WEATHER))),
	       boolean(elevation->gps_referenced), elevation->gain_m, elevation->loss_m);
	number(writer, elevation->started ? elevation->barometric_m + elevation->gps_offset_m : (double)NAN, 3);
	append(writer, "},\"walking\":{\"started\":%s,\"running\":%s,\"gps_active\":%s,"
	       "\"motion_ready\":%s,\"steps\":%u,\"estimated_m\":%.3f,\"distance_m\":%.3f},",
	       boolean(walk->started), boolean(walk->running), boolean(walk->gps_active),
	       boolean(walk->motion_ready), walk->steps, estimated_m, walk->gps_distance_m + estimated_m);
	append(writer, "\"return\":{\"marked\":%s,\"distance_m\":", boolean(s->has_start));
	number(writer, s->return_valid ? s->return_distance_m : (double)NAN, 3);
	append(writer, ",\"bearing_deg\":");
	number(writer, s->return_bearing_deg, 3);
	append(writer, ",\"arrow_deg\":");
	number(writer, s->return_arrow_deg, 3);
	append(writer, "}");
}

static void write_settings(struct json_writer *writer, const struct sensor_snapshot *s)
{
	const struct app_preferences *p = &s->settings;

	append(writer, "\"settings\":{\"disabled_mask\":%u,\"step_cm\":%u,"
	       "\"declination_minutes\":%d,\"utc_offset_minutes\":%d,\"clock_hours\":%u,"
	       "\"oled_inverted\":%s,\"units\":[", p->disabled_sensors, p->walking_step_cm,
	       p->declination_minutes, p->time.utc_offset_minutes, p->time.twelve_hour ? 12U : 24U,
	       boolean(p->display.inverted));
	for (size_t i = 0; i < PAGE_COUNT; i++) {
		append(writer, "%s%u", i ? "," : "", p->display.units[i]);
	}
	append(writer, "],\"fusion_units\":[");
	for (size_t i = 0; i < FUSION_TOOL_COUNT; i++) {
		append(writer, "%s%u", i ? "," : "", p->fusion_units[i]);
	}
	append(writer, "],\"altitude_calibration\":{\"active\":%s,\"reference_pa\":%.2f",
	       boolean(p->altitude.reference_cpa != 0), app_altitude_reference_pa(p));
	if (p->altitude.reference_cpa != 0) {
		append(writer, ",\"altitude_m\":%.2f,\"pressure_pa\":%.2f",
		       p->altitude.altitude_cm / 100.0, p->altitude.pressure_cpa / 100.0);
	}
	append(writer, "}}");
}

/* Read current transport diagnostics so a USB or Wi-Fi client can inspect the BLE link. */
static void write_bluetooth(struct json_writer *writer, const struct sensor_snapshot *snapshot)
{
	ARG_UNUSED(snapshot);
#if defined(CONFIG_SENSOR_API_BLE)
	struct sensor_ble_status status;

	sensor_ble_get_status(&status);
	append(writer, "\"bluetooth\":{\"state\":\"%s\",\"name\":\"%s\","
	       "\"notifications_queued\":%" PRIu32 ",\"notify_errors\":%" PRIu32
	       ",\"last_error\":%d,\"disconnect_reason\":%u}",
	       status.state, CONFIG_BT_DEVICE_NAME, status.notifications_queued,
	       status.notify_errors, status.last_error, (unsigned int)status.disconnect_reason);
#else
	append(writer, "\"bluetooth\":{\"state\":\"disabled\"}");
#endif
}

static const struct {
	const char *name;
	void (*write)(struct json_writer *, const struct sensor_snapshot *);
} groups[] = {
	{"environment", write_environment},
	{"gps", write_gps},
	{"tools", write_tools},
	{"settings", write_settings},
	{"bluetooth", write_bluetooth},
};

static const char *write_snapshot(struct json_writer *writer, const struct api_request *request)
{
	struct sensor_snapshot snapshot;

	if (!sensor_api_get_snapshot(&snapshot)) {
		return "starting";
	}

	bool all = request->group == NULL || strcmp(request->group, "all") == 0;
	bool matched = false;

	append(writer, ",\"ok\":true,\"data\":{\"sampled_ms\":%" PRId64
	       ",\"age_ms\":%" PRId64, snapshot.sampled_ms,
	       MAX(0, k_uptime_get() - snapshot.sampled_ms));
	for (size_t i = 0; i < ARRAY_SIZE(groups); i++) {
		if (all || strcmp(request->group, groups[i].name) == 0) {
			append(writer, ",");
			groups[i].write(writer, &snapshot);
			matched = true;
		}
	}
	append(writer, "}}");
	return matched ? NULL : "unknown_group";
}

/* All three transports use the same request IDs, commands and response fields. */
int sensor_api_reply(char *request, size_t length, char *reply, size_t capacity)
{
	struct api_request parsed = {0};
	int64_t fields = json_obj_parse(request, length, request_fields,
					ARRAY_SIZE(request_fields), &parsed);
	struct json_writer writer = {.buffer = reply, .capacity = capacity};
	const char *error = NULL;

	append(&writer, "{\"v\":%d,\"id\":%" PRId32, SENSOR_API_VERSION, parsed.id);
	size_t header_length = writer.used;

	if (fields < 0 || (fields & REQUEST_REQUIRED) != REQUEST_REQUIRED || parsed.id < 0) {
		error = "invalid_request";
	} else if (parsed.v != SENSOR_API_VERSION) {
		error = "unsupported_version";
	} else if (strcmp(parsed.op, "get_state") == 0) {
		error = write_snapshot(&writer, &parsed);
	} else {
		error = run_command(&parsed, fields);
		if (error == NULL) {
			append(&writer, ",\"ok\":true}");
		}
	}
	if (error != NULL || writer.overflow) {
		writer.used = header_length;
		writer.overflow = false;
		append(&writer, ",\"ok\":false,\"error\":\"%s\"}", error ? error : "response_too_large");
	}
	return writer.overflow ? -ENOSPC : (int)writer.used;
}
