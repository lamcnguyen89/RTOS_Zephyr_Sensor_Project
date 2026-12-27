#ifndef SENSOR_DISPLAY_SE100_GPS_COMPASS_H
#define SENSOR_DISPLAY_SE100_GPS_COMPASS_H

#include <stdint.h>
#include <zephyr/drivers/gnss.h>

#include "trip.h"

void se100_init(void);
void se100_set_gps_enabled(bool enabled);
void se100_poll_gps(void);
bool se100_read_gps(struct gnss_data *data);
bool se100_read_gps_sample(struct gnss_data *data, int64_t *received_at_ms);
struct trip_stats se100_read_trip(void);
void se100_toggle_trip(void);
bool se100_set_trip_running(bool running);

struct return_fix {
	enum trip_gps_status gps_status;
	bool has_start;
	struct navigation_data current;
	struct navigation_data start;
};

bool se100_mark_start(void);
struct return_fix se100_read_return_fix(void);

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
