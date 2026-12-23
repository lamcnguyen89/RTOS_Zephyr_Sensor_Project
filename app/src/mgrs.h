#ifndef SENSOR_DISPLAY_MGRS_H
#define SENSOR_DISPLAY_MGRS_H

#include <stdbool.h>
#include <stdint.h>

struct mgrs_coordinate {
	uint8_t zone; /* Zero for polar (UPS) coordinates. */
	char band;
	char square[3];
	/* Decimeters from the southwest corner of the 100 km square. */
	unsigned int easting_dm;
	unsigned int northing_dm;
};

/* Convert WGS 84 latitude and longitude in degrees to an extended MGRS grid reference. */
bool mgrs_from_degrees(double latitude, double longitude, struct mgrs_coordinate *grid);

#endif
