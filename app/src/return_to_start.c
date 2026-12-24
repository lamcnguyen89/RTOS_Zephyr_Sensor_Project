#include <math.h>

#include "return_to_start.h"

#define RAD_PER_NANODEG 1.7453292519943295e-11
#define EARTH_MEAN_RADIUS_M 6371008.8

bool return_position_valid(const struct navigation_data *position)
{
	return position->latitude >= -90000000000LL && position->latitude <= 90000000000LL &&
	       position->longitude >= -180000000000LL && position->longitude <= 180000000000LL;
}

bool return_navigation_from(const struct navigation_data *current,
			    const struct navigation_data *start, struct return_navigation *result)
{
	if (!return_position_valid(current) || !return_position_valid(start)) {
		return false;
	}

	double from_lat = current->latitude * RAD_PER_NANODEG;
	double to_lat = start->latitude * RAD_PER_NANODEG;
	double delta_lon = (start->longitude - current->longitude) * RAD_PER_NANODEG;
	double lon_cos = cos(delta_lon);
	double from_sin = sin(from_lat), from_cos = cos(from_lat);
	double to_sin = sin(to_lat), to_cos = cos(to_lat);

	/* Resolve the target's unit vector into local east, north, and up.
	 * atan2 of the horizontal length and up gives the great-circle angle.
	 */
	double east = to_cos * sin(delta_lon);
	double north = from_cos * to_sin - from_sin * to_cos * lon_cos;
	double up = from_sin * to_sin + from_cos * to_cos * lon_cos;
	double horizontal = hypot(east, north);

	result->distance_m = EARTH_MEAN_RADIUS_M * atan2(horizontal, up);
	result->bearing_valid = horizontal > 1e-12 && fabs(from_cos) > 1e-12;
	result->bearing_rad = result->bearing_valid ? atan2(east, north) : 0;
	return true;
}
