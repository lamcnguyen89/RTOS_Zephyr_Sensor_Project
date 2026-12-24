#ifndef SENSOR_DISPLAY_WALKING_H
#define SENSOR_DISPLAY_WALKING_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define WALK_STEP_MIN_CM 20
#define WALK_STEP_DEFAULT_CM 70
#define WALK_STEP_MAX_CM 150
#define WALK_PENDING_STEPS 16

struct walking_session {
	bool started;
	bool running;
	bool gps_active;
	bool motion_ready;
	uint8_t step_length_cm;
	uint16_t step_counter;
	uint32_t steps;
	uint32_t estimated_steps;
	uint32_t gps_speed_mm_s;
	double gps_distance_m;
	int64_t motion_at_ms;
	int64_t last_fix_at_ms;
	int64_t gps_boundary_ms;
	int64_t pending_at_ms[WALK_PENDING_STEPS];
	uint16_t pending_steps[WALK_PENDING_STEPS];
	size_t pending_count;
};

void walking_start(struct walking_session *walk, uint8_t step_length_cm, int64_t now_ms);
void walking_stop(struct walking_session *walk);
void walking_gps_fix(struct walking_session *walk, int64_t at_ms, uint32_t speed_mm_s);
void walking_gps_gap(struct walking_session *walk);
void walking_step_sample(struct walking_session *walk, int64_t at_ms, uint16_t counter);
void walking_motion_gap(struct walking_session *walk);

#endif
