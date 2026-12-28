#ifndef SENSOR_BLE_H
#define SENSOR_BLE_H

#include <stdint.h>

/* The API reads a copy of these diagnostics for all three dashboards. */
struct sensor_ble_status {
	const char *state;
	uint32_t notifications_queued;
	uint32_t notify_errors;
	int last_error;
	uint8_t disconnect_reason;
};

void sensor_ble_get_status(struct sensor_ble_status *status);

#endif
