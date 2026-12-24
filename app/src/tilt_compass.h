#ifndef SENSOR_DISPLAY_TILT_COMPASS_H
#define SENSOR_DISPLAY_TILT_COMPASS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Offset and radius in thousandths of a microtesla for each magnetometer axis. */
struct tilt_compass_calibration {
	int32_t offset[3];
	int32_t radius[3];
};

bool tilt_compass_calibrated(const struct tilt_compass_calibration *calibration);
bool tilt_compass_calibrate(const float samples[][3], size_t count,
			    struct tilt_compass_calibration *calibration);

/* The vectors share a frame, with +X forward and +Z up when the unit is flat.
 * Returns 0 and a magnetic angle in radians, or a negative errno.
 */
int tilt_compass_heading(const double accel_g[3], const double field_ut[3],
			 const struct tilt_compass_calibration *calibration, double *angle);

#endif
