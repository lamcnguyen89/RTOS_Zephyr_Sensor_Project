#include "trip.h"

#define MAX_FIX_AGE_MS 4000
#define MAX_HDOP_MILLI 5000
#define MOVING_SPEED_MM_S 500

static enum trip_gps_status gps_status(const struct trip *trip, int64_t now)
{
	if (now - trip->latest_fix_at >= MAX_FIX_AGE_MS) {
		return TRIP_NO_GPS_DATA;
	}
	return trip->stats.gps_status;
}

enum trip_gps_status trip_fix_status(const struct gnss_data *data)
{
	if (data->info.fix_status != GNSS_FIX_STATUS_GNSS_FIX &&
	    data->info.fix_status != GNSS_FIX_STATUS_DGNSS_FIX) {
		return TRIP_NO_GPS_FIX;
	}
	if (data->info.hdop == 0 || data->info.hdop > MAX_HDOP_MILLI) {
		return TRIP_WEAK_GPS_FIX;
	}
	return TRIP_GPS_READY;
}

void trip_update(struct trip *trip, const struct gnss_data *data, int64_t now)
{
	enum trip_gps_status status = trip_fix_status(data);
	uint32_t speed = data->nav_data.speed >= MOVING_SPEED_MM_S ? data->nav_data.speed : 0;

	if (trip->stats.running && status == TRIP_GPS_READY &&
	    gps_status(trip, now) == TRIP_GPS_READY) {
		int64_t from = trip->latest_fix_at > trip->started_at ?
			       trip->latest_fix_at : trip->started_at;
		int64_t interval_ms = now - from;

		/* Integrate the receiver's ground speed between adjacent usable
		 * samples. On a stop or start, treat half the interval as moving.
		 */
		trip->stats.distance_m += ((double)trip->speed_mm_s + speed) *
					 interval_ms / 2000000.0;
		if (trip->speed_mm_s > 0 && speed > 0) {
			trip->stats.moving_ms += interval_ms;
		} else if (trip->speed_mm_s > 0 || speed > 0) {
			trip->stats.moving_ms += interval_ms / 2;
		}
	}
	trip->stats.gps_status = status;
	trip->latest_fix_at = now;
	trip->speed_mm_s = speed;
}

void trip_clear_fix(struct trip *trip)
{
	trip->stats.gps_status = TRIP_NO_GPS_DATA;
}

void trip_toggle(struct trip *trip, int64_t now)
{
	if (trip->stats.running) {
		trip->stats.elapsed_ms = now - trip->started_at;
		trip->stats.running = false;
	} else if (gps_status(trip, now) == TRIP_GPS_READY) {
		trip->started_at = now;
		trip->stats = (struct trip_stats){
			.gps_status = TRIP_GPS_READY,
			.started = true,
			.running = true,
		};
	}
}

struct trip_stats trip_read(const struct trip *trip, int64_t now)
{
	struct trip_stats stats = trip->stats;

	stats.gps_status = gps_status(trip, now);
	if (stats.running) {
		stats.elapsed_ms = now - trip->started_at;
	}
	return stats;
}
