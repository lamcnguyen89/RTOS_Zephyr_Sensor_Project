#include "sensor_api.h"

#include <string.h>
#include <zephyr/device.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/kernel.h>
#include <zephyr/irq.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/logging/log_backend.h>
#include <zephyr/logging/log_backend_std.h>
#include <zephyr/logging/log_output.h>
#include <zephyr/sys/ring_buffer.h>

#define API_PREFIX "@sensor "

static const struct device *const usb_uart = DEVICE_DT_GET(DT_CHOSEN(zephyr_console));
K_MUTEX_DEFINE(tx_lock);
RING_BUF_DECLARE(rx_ring, 512);
K_SEM_DEFINE(rx_ready, 0, 1);
static bool panic_mode;
static atomic_t rx_overflow;

static void uart_write(const char *data, size_t length)
{
	for (size_t i = 0; i < length; i++) {
		uart_poll_out(usb_uart, data[i]);
	}
}

/* Keep diagnostic traffic on the same port, serialized with JSON replies. */
static int write_log(uint8_t *data, size_t length, void *context)
{
	ARG_UNUSED(context);
	uart_write((const char *)data, length);
	return length;
}

static uint8_t log_buffer[128];
LOG_OUTPUT_DEFINE(usb_log_output, write_log, log_buffer, sizeof(log_buffer));

static void process_log(const struct log_backend *backend, union log_msg_generic *message)
{
	ARG_UNUSED(backend);
	bool lock = !panic_mode;

	if (lock) {
		k_mutex_lock(&tx_lock, K_FOREVER);
	}
	log_output_msg_process(&usb_log_output, &message->log, log_backend_std_get_flags());
	if (lock) {
		k_mutex_unlock(&tx_lock);
	}
}

static void panic_log(const struct log_backend *backend)
{
	ARG_UNUSED(backend);
	panic_mode = true;
	log_backend_std_panic(&usb_log_output);
}

static const struct log_backend_api log_api = {
	.process = process_log,
	.panic = panic_log,
};
LOG_BACKEND_DEFINE(sensor_usb_log, log_api, true);

static void receive_irq(const struct device *device, void *context)
{
	ARG_UNUSED(context);
	uint8_t bytes[64];

	if (!uart_irq_update(device) || !uart_irq_rx_ready(device)) {
		return;
	}

	int count;

	while ((count = uart_fifo_read(device, bytes, sizeof(bytes))) > 0) {
		if (ring_buf_put(&rx_ring, bytes, count) != count) {
			atomic_set(&rx_overflow, 1);
		}
	}
	k_sem_give(&rx_ready);
}

static void usb_worker(void *a, void *b, void *c)
{
	ARG_UNUSED(a);
	ARG_UNUSED(b);
	ARG_UNUSED(c);
	/* The worker fills these scratch buffers before sending any of their contents. */
	static __noinit char line[SENSOR_API_REQUEST_SIZE + sizeof(API_PREFIX)];
	static __noinit char reply[SENSOR_API_RESPONSE_SIZE];
	size_t used = 0;
	bool oversized = false;
	uint8_t byte;

	if (!device_is_ready(usb_uart) ||
	    uart_irq_callback_user_data_set(usb_uart, receive_irq, NULL) < 0) {
		return;
	}
	uart_irq_rx_enable(usb_uart);

	for (;;) {
		k_sem_take(&rx_ready, K_FOREVER);
		for (;;) {
			unsigned int key = irq_lock();

			if (atomic_clear(&rx_overflow)) {
				ring_buf_reset(&rx_ring);
				used = 0;
				oversized = true;
			}
			uint32_t received = ring_buf_get(&rx_ring, &byte, 1);

			irq_unlock(key);
			if (received == 0) {
				break;
			}
			if (byte != '\n') {
				if (used < sizeof(line) - 1) {
					line[used++] = byte;
				} else {
					oversized = true;
				}
				continue;
			}
			/* The prefix separates API lines from ordinary console traffic on UART0. */
			if (used > sizeof(API_PREFIX) - 1 &&
			    memcmp(line, API_PREFIX, sizeof(API_PREFIX) - 1) == 0) {
				if (used && line[used - 1] == '\r') {
					used--;
				}
				int length;

				if (oversized) {
					const char error[] =
						"{\"v\":1,\"id\":0,\"ok\":false,\"error\":\"request_too_large\"}";

					memcpy(reply, error, sizeof(error));
					length = sizeof(error) - 1;
				} else {
					length = sensor_api_reply(line + sizeof(API_PREFIX) - 1,
						used - (sizeof(API_PREFIX) - 1), reply, sizeof(reply));
				}
				if (length > 0) {
					k_mutex_lock(&tx_lock, K_FOREVER);
					uart_write(API_PREFIX, sizeof(API_PREFIX) - 1);
					uart_write(reply, length);
					uart_write("\r\n", 2);
					k_mutex_unlock(&tx_lock);
				}
			}
			used = 0;
			oversized = false;
		}
	}
}

K_THREAD_DEFINE(sensor_usb, 4096, usb_worker, NULL, NULL, NULL, 8, 0, 0);
