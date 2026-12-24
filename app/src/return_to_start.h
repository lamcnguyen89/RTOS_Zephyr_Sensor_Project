#ifndef SENSOR_DISPLAY_RETURN_TO_START_H
#define SENSOR_DISPLAY_RETURN_TO_START_H

#include <stdbool.h>
#include <zephyr/data/navigation.h>

struct return_navigation {
	double distance_m;
	double bearing_rad; /* Clockwise from true north. */
	bool bearing_valid;
};

bool return_position_valid(const struct navigation_data *position);
bool return_navigation_from(const struct navigation_data *current,
			    const struct navigation_data *start, struct return_navigation *result);

#endif
