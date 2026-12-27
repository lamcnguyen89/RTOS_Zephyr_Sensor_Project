#ifndef SENSOR_DISPLAY_ELEVATION_H
#define SENSOR_DISPLAY_ELEVATION_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define ELEVATION_GPS_WINDOW 5

struct elevation_gps_sample {
	int64_t received_at_ms;
	double altitude_m;
};

enum elevation_trend {
	ELEVATION_LEVEL,
	ELEVATION_CLIMBING,
	ELEVATION_DESCENDING,
};

struct elevation {
	bool started;
	bool running;
	bool has_pressure;
	bool gps_referenced;
	double gain_m;
	double loss_m;
	double barometric_m;
	double gps_offset_m;
	double drift_correction_m;
	double extremum_m;
	enum elevation_trend trend;
	int64_t pressure_at_ms;
	int64_t gps_at_ms;
	double gps_offsets[ELEVATION_GPS_WINDOW];
	size_t gps_count;
	size_t gps_next;
};

double elevation_reference_pressure(double pressure_pa, double altitude_m);
double elevation_barometric_altitude(double pressure_pa, double reference_pa);
void elevation_start(struct elevation *session, double barometric_m, int64_t now_ms);
void elevation_stop(struct elevation *session);
void elevation_pressure_gap(struct elevation *session);
void elevation_update(struct elevation *session, double barometric_m, int64_t now_ms,
		      const struct elevation_gps_sample *gps);

#endif
