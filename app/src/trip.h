#ifndef SENSOR_DISPLAY_TRIP_H
#define SENSOR_DISPLAY_TRIP_H

#include <stdbool.h>
#include <stdint.h>
#include <zephyr/drivers/gnss.h>

enum trip_gps_status {
	TRIP_NO_GPS_DATA,
	TRIP_NO_GPS_FIX,
	TRIP_WEAK_GPS_FIX,
	TRIP_GPS_READY,
};

struct trip_stats {
	enum trip_gps_status gps_status;
	bool started;
	bool running;
	double distance_m;
	int64_t elapsed_ms;
	int64_t moving_ms;
};

struct trip {
	struct trip_stats stats;
	int64_t started_at;
	int64_t latest_fix_at;
	uint32_t speed_mm_s;
};

enum trip_gps_status trip_fix_status(const struct gnss_data *data);

/* All times are monotonic milliseconds. The caller serializes access. */
void trip_update(struct trip *trip, const struct gnss_data *data, int64_t now);
void trip_clear_fix(struct trip *trip);
void trip_toggle(struct trip *trip, int64_t now);
struct trip_stats trip_read(const struct trip *trip, int64_t now);

#endif
