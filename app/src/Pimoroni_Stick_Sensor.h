/* Include guard allows multiple source files to share these declarations. */
#ifndef PIMORONI_STICK_SENSOR_H_
#define PIMORONI_STICK_SENSOR_H_

#include <stdbool.h>
#include <stdint.h>

struct optical_reading {
	double lux;                /* Estimated illuminance from both ALS channels. */
	uint16_t proximity;        /* Raw 11-bit sensor count, from 0 through 2047. */
	bool light_valid;          /* Check before using lux. */
	bool proximity_saturated;  /* The proximity detector reached saturation. */
};

/* Both arrays store samples in sensor-axis order X, Y, Z. */
struct motion_reading {
	double accel_g[3];
	double gyro_dps[3];
};

/* Initialize each device before reading it. The functions return zero on
 * success or a negative error code. Readings are usable after a successful read.
 */
int ltr559_init(void);
int ltr559_read(struct optical_reading *reading);
int lsm6ds3tr_init(void);
int lsm6ds3tr_read(struct motion_reading *reading);
int lsm6ds3tr_set_pedometer(bool enabled);
int lsm6ds3tr_read_steps(uint16_t *steps);

#endif
