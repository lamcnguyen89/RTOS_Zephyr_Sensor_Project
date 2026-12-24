#include <string.h>

#include "walking.h"

#define MAX_GPS_INTERVAL_MS 4000
#define MIN_GPS_SPEED_MM_S 300
#define STEP_COUNT_BURST_ALLOWANCE 8
#define MIN_PLAUSIBLE_STEP_MS 150

void walking_start(struct walking_session *walk, uint8_t step_length_cm, int64_t now_ms)
{
	*walk = (struct walking_session){
		.started = true,
		.running = true,
		.step_length_cm = step_length_cm,
		.last_fix_at_ms = -1,
		.gps_boundary_ms = now_ms,
		.motion_at_ms = now_ms,
	};
}

void walking_gps_gap(struct walking_session *walk)
{
	/* The last usable GPS fix is the end of confirmed GPS distance. */
	for (size_t i = 0; i < walk->pending_count; i++) {
		walk->estimated_steps += walk->pending_steps[i];
	}
	walk->pending_count = 0;
	walk->gps_active = false;
}

void walking_stop(struct walking_session *walk)
{
	walking_gps_gap(walk);
	walk->running = false;
}

void walking_gps_fix(struct walking_session *walk, int64_t at_ms, uint32_t speed_mm_s)
{
	if (!walk->running || at_ms <= walk->last_fix_at_ms) {
		return;
	}
	if (speed_mm_s < MIN_GPS_SPEED_MM_S) {
		speed_mm_s = 0;
	}

	if (walk->gps_active && at_ms - walk->last_fix_at_ms < MAX_GPS_INTERVAL_MS) {
		if (at_ms > walk->gps_boundary_ms) {
			int64_t elapsed_ms = at_ms - walk->gps_boundary_ms;

			walk->gps_distance_m += ((double)walk->gps_speed_mm_s + speed_mm_s) *
						elapsed_ms / 2000000.0;
			walk->gps_boundary_ms = at_ms;
		}

		/* These steps were inside the GPS interval, so discard their
		 * distance estimates. Keep any steps after the fix timestamp.
		 */
		size_t covered = 0;

		while (covered < walk->pending_count && walk->pending_at_ms[covered] <= at_ms) {
			covered++;
		}
		walk->pending_count -= covered;
		memmove(walk->pending_at_ms, &walk->pending_at_ms[covered],
			walk->pending_count * sizeof(walk->pending_at_ms[0]));
		memmove(walk->pending_steps, &walk->pending_steps[covered],
			walk->pending_count * sizeof(walk->pending_steps[0]));
	} else {
		walking_gps_gap(walk);
		/* A returning fix only anchors the next interval. Motion may
		 * already have been accounted for up to the last sample.
		 */
		walk->gps_boundary_ms = at_ms > walk->motion_at_ms ? at_ms : walk->motion_at_ms;
		walk->gps_active = true;
	}
	walk->last_fix_at_ms = at_ms;
	walk->gps_speed_mm_s = speed_mm_s;
}

void walking_motion_gap(struct walking_session *walk)
{
	walk->motion_ready = false;
}

void walking_step_sample(struct walking_session *walk, int64_t at_ms, uint16_t counter)
{
	if (!walk->running) {
		return;
	}

	int64_t elapsed_ms = at_ms - walk->motion_at_ms;
	uint16_t steps = (uint16_t)(counter - walk->step_counter);
	bool had_motion = walk->motion_ready;

	walk->step_counter = counter;
	walk->motion_at_ms = at_ms;
	walk->motion_ready = true;

	/* The counter can wrap. Reject implausible deltas, such as a reset
	 * away from the wrap point, and use the new reading as the baseline.
	 */
	if (!had_motion || steps == 0 ||
	    steps > STEP_COUNT_BURST_ALLOWANCE + elapsed_ms / MIN_PLAUSIBLE_STEP_MS) {
		return;
	}

	walk->steps += steps;
	if (!walk->gps_active) {
		walk->estimated_steps += steps;
	} else if (at_ms > walk->gps_boundary_ms) {
		if (walk->pending_count < WALK_PENDING_STEPS) {
			walk->pending_steps[walk->pending_count] = steps;
			walk->pending_at_ms[walk->pending_count++] = at_ms;
		} else {
			walking_gps_gap(walk);
			walk->estimated_steps += steps;
		}
	}
}
