#include <errno.h>
#include <math.h>

#include "tilt_compass.h"

#define MIN_CAL_RADIUS_MILLIUT 5000
#define MIN_CAL_SAMPLES 30
#define MIN_OCTANT_COMPONENT 0.15
#define MIN_ACCEL_G 0.85
#define MAX_ACCEL_G 1.15
#define MIN_FORWARD_HORIZONTAL 0.17
#define MIN_HORIZONTAL_FIELD_UT 2.0

bool tilt_compass_calibrated(const struct tilt_compass_calibration *calibration)
{
	return calibration->radius[0] >= MIN_CAL_RADIUS_MILLIUT &&
	       calibration->radius[1] >= MIN_CAL_RADIUS_MILLIUT &&
	       calibration->radius[2] >= MIN_CAL_RADIUS_MILLIUT;
}

bool tilt_compass_calibrate(const float samples[][3], size_t count,
			    struct tilt_compass_calibration *calibration)
{
	if (count < MIN_CAL_SAMPLES) {
		return false;
	}

	double offset[3], radius[3];

	for (size_t axis = 0; axis < 3; axis++) {
		double low = samples[0][axis];
		double high = low;

		for (size_t sample = 1; sample < count; sample++) {
			low = fmin(low, samples[sample][axis]);
			high = fmax(high, samples[sample][axis]);
		}
		offset[axis] = (high + low) / 2;
		radius[axis] = (high - low) / 2;
		if (radius[axis] * 1000 < MIN_CAL_RADIUS_MILLIUT) {
			return false;
		}
	}

	/* Require samples inside all eight octants around the fitted center.
	 * Samples near a dividing plane cannot count toward coverage.
	 */
	unsigned int octants = 0;

	for (size_t sample = 0; sample < count; sample++) {
		double x = ((double)samples[sample][0] - offset[0]) / radius[0];
		double y = ((double)samples[sample][1] - offset[1]) / radius[1];
		double z = ((double)samples[sample][2] - offset[2]) / radius[2];

		if (fabs(x) >= MIN_OCTANT_COMPONENT && fabs(y) >= MIN_OCTANT_COMPONENT &&
		    fabs(z) >= MIN_OCTANT_COMPONENT) {
			unsigned int octant = (x > 0) | ((y > 0) << 1) | ((z > 0) << 2);

			octants |= 1U << octant;
		}
	}
	if (octants != 0xff) {
		return false;
	}

	for (size_t axis = 0; axis < 3; axis++) {
		calibration->offset[axis] = (int32_t)round(offset[axis] * 1000);
		calibration->radius[axis] = (int32_t)round(radius[axis] * 1000);
	}
	return true;
}

int tilt_compass_heading(const double accel_g[3], const double field_ut[3],
			 const struct tilt_compass_calibration *calibration, double *angle)
{
	double norm = sqrt(accel_g[0] * accel_g[0] + accel_g[1] * accel_g[1] +
			   accel_g[2] * accel_g[2]);

	if (!isfinite(norm) || norm < MIN_ACCEL_G || norm > MAX_ACCEL_G) {
		return -EAGAIN;
	}

	double up[] = {accel_g[0] / norm, accel_g[1] / norm, accel_g[2] / norm};
	double forward_horizontal = sqrt(up[1] * up[1] + up[2] * up[2]);

	if (forward_horizontal < MIN_FORWARD_HORIZONTAL) {
		return -ERANGE;
	}

	double field[] = {field_ut[0], field_ut[1], field_ut[2]};

	if (tilt_compass_calibrated(calibration)) {
		double mean_radius = ((double)calibration->radius[0] + calibration->radius[1] +
				      calibration->radius[2]) / 3;

		for (size_t axis = 0; axis < 3; axis++) {
			field[axis] = (field[axis] - calibration->offset[axis] / 1000.0) *
				      (mean_radius / calibration->radius[axis]);
		}
	}

	/* Project the field along the horizontal component of +X and the
	 * perpendicular horizontal axis (up cross +X).
	 */
	double vertical = field[0] * up[0] + field[1] * up[1] + field[2] * up[2];
	double forward = (field[0] - up[0] * vertical) / forward_horizontal;
	double sideways = (up[2] * field[1] - up[1] * field[2]) / forward_horizontal;
	double horizontal_squared = forward * forward + sideways * sideways;

	if (!isfinite(horizontal_squared) ||
	    horizontal_squared < MIN_HORIZONTAL_FIELD_UT * MIN_HORIZONTAL_FIELD_UT) {
		return -ENODATA;
	}

	*angle = atan2(sideways, forward);
	return 0;
}
