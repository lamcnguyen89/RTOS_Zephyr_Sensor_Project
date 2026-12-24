#ifndef SENSOR_DISPLAY_SE100_GPS_COMPASS_H
#define SENSOR_DISPLAY_SE100_GPS_COMPASS_H

#include <stdint.h>
#include <zephyr/drivers/gnss.h>

#include "trip.h"

void se100_init(void);
void se100_set_gps_enabled(bool enabled);
void se100_poll_gps(void);
bool se100_read_gps(struct gnss_data *data);
struct trip_stats se100_read_trip(void);
void se100_toggle_trip(void);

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

int se100_read_compass(double field_ut[3]);

#endif
