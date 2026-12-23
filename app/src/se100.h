#ifndef SENSOR_DISPLAY_SE100_H
#define SENSOR_DISPLAY_SE100_H

#include <zephyr/drivers/gnss.h>

void se100_init(void);
void se100_poll_gps(void);
bool se100_read_gps(struct gnss_data *data);
int se100_read_compass(double field_ut[3]);

#endif
