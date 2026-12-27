#include <math.h>

#include "elevation.h"

#define BARO_SMOOTHING_MS 1500.0
#define ALTITUDE_REVERSAL_M 3.0
#define MAX_SAMPLE_GAP_MS 4000
#define GPS_CORRECTION_MS 60000.0
#define GPS_CORRECTION_DEADBAND_M 4.0
#define MAX_GPS_CORRECTION_M_PER_MS 0.00005

#define BAROMETRIC_HEIGHT_M 44330.0
#define BAROMETRIC_EXPONENT 5.255

double elevation_reference_pressure(double pressure_pa, double altitude_m)
{
	if (!isfinite(pressure_pa) || pressure_pa <= 0 || !isfinite(altitude_m) ||
	    altitude_m >= BAROMETRIC_HEIGHT_M) {
		return NAN;
	}
	return pressure_pa / pow(1.0 - altitude_m / BAROMETRIC_HEIGHT_M, BAROMETRIC_EXPONENT);
}

double elevation_barometric_altitude(double pressure_pa, double reference_pa)
{
	return BAROMETRIC_HEIGHT_M * (1.0 - pow(pressure_pa / reference_pa, 1.0 / BAROMETRIC_EXPONENT));
}

void elevation_start(struct elevation *session, double barometric_m, int64_t now_ms)
{
	*session = (struct elevation){
		.started = true,
		.running = true,
		.has_pressure = true,
		.barometric_m = barometric_m,
		.extremum_m = barometric_m,
		.pressure_at_ms = now_ms,
		.gps_at_ms = -1,
	};
}

void elevation_stop(struct elevation *session)
{
	session->running = false;
}

void elevation_pressure_gap(struct elevation *session)
{
	session->has_pressure = false;
	session->gps_referenced = false;
	session->gps_count = 0;
	session->gps_next = 0;
}

static double median_gps_offset(const struct elevation *session)
{
	double sorted[ELEVATION_GPS_WINDOW];

	for (size_t i = 0; i < ELEVATION_GPS_WINDOW; i++) {
		double value = session->gps_offsets[i];
		size_t position = i;

		while (position > 0 && sorted[position - 1] > value) {
			sorted[position] = sorted[position - 1];
			position--;
		}
		sorted[position] = value;
	}
	return sorted[ELEVATION_GPS_WINDOW / 2];
}

static void update_gps_reference(struct elevation *session, const struct elevation_gps_sample *gps)
{
	if (gps == NULL || gps->received_at_ms <= session->gps_at_ms) {
		return;
	}
	int64_t interval_ms = gps->received_at_ms - session->gps_at_ms;

	if (interval_ms > MAX_SAMPLE_GAP_MS) {
		session->gps_count = 0;
		session->gps_next = 0;
	}
	session->gps_at_ms = gps->received_at_ms;
	session->gps_offsets[session->gps_next] = gps->altitude_m - session->barometric_m;
	session->gps_next = (session->gps_next + 1) % ELEVATION_GPS_WINDOW;
	if (session->gps_count < ELEVATION_GPS_WINDOW) {
		session->gps_count++;
	}
	if (session->gps_count < ELEVATION_GPS_WINDOW) {
		return;
	}

	double offset_m = median_gps_offset(session);

	if (!session->gps_referenced) {
		/* Establish the absolute datum without counting the initial shift as travel. */
		session->gps_offset_m = offset_m;
		session->gps_referenced = true;
		return;
	}

	double error_m = offset_m - session->gps_offset_m;
	double outside_deadband_m = fabs(error_m) - GPS_CORRECTION_DEADBAND_M;

	if (outside_deadband_m > 0) {
		double max_correction_m = MAX_GPS_CORRECTION_M_PER_MS * interval_ms;
		double correction_m = copysign(fmin(outside_deadband_m * interval_ms / GPS_CORRECTION_MS,
						   max_correction_m), error_m);

		session->gps_offset_m += correction_m;
		session->drift_correction_m += correction_m;
	}
}

static void accumulate(struct elevation *session, double altitude_m)
{
	double change_m = altitude_m - session->extremum_m;

	/* Continue counting in the current direction. A reversal first has
	 * to move far enough from the last extremum to reject small swings.
	 */
	if (change_m > 0 &&
	    (session->trend == ELEVATION_CLIMBING || change_m >= ALTITUDE_REVERSAL_M)) {
		session->gain_m += change_m;
		session->extremum_m = altitude_m;
		session->trend = ELEVATION_CLIMBING;
	} else if (change_m < 0 &&
		   (session->trend == ELEVATION_DESCENDING || change_m <= -ALTITUDE_REVERSAL_M)) {
		session->loss_m -= change_m;
		session->extremum_m = altitude_m;
		session->trend = ELEVATION_DESCENDING;
	}
}

void elevation_update(struct elevation *session, double barometric_m, int64_t now_ms,
		      const struct elevation_gps_sample *gps)
{
	if (!session->running) {
		return;
	}
	int64_t interval_ms = now_ms - session->pressure_at_ms;
	bool resume = !session->has_pressure || interval_ms > MAX_SAMPLE_GAP_MS;

	if (resume) {
		elevation_pressure_gap(session);
		session->barometric_m = barometric_m;
	} else if (interval_ms > 0) {
		double weight = interval_ms / (BARO_SMOOTHING_MS + interval_ms);

		session->barometric_m += weight * (barometric_m - session->barometric_m);
	}
	session->has_pressure = true;
	session->pressure_at_ms = now_ms;
	update_gps_reference(session, gps);

	double altitude_m = session->barometric_m + session->drift_correction_m;

	if (resume) {
		session->extremum_m = altitude_m;
		session->trend = ELEVATION_LEVEL;
	} else {
		accumulate(session, altitude_m);
	}
}
