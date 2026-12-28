#include "sensor_api.h"
#include "sensor_ble.h"

#include <math.h>
#include <string.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/byteorder.h>

LOG_MODULE_REGISTER(sensor_ble, LOG_LEVEL_INF);

#define SERVICE_UUID BT_UUID_128_ENCODE(0xf0909608, 0x3c12, 0x40af, 0x8fda, 0x06757647351f)
#define WEATHER_UUID BT_UUID_128_ENCODE(0xf0909609, 0x3c12, 0x40af, 0x8fda, 0x06757647351f)
#define REQUEST_UUID BT_UUID_128_ENCODE(0xf090960a, 0x3c12, 0x40af, 0x8fda, 0x06757647351f)
#define RESPONSE_UUID BT_UUID_128_ENCODE(0xf090960b, 0x3c12, 0x40af, 0x8fda, 0x06757647351f)
#define WEATHER_VERSION 1
#define WEATHER_SIZE 14

K_MUTEX_DEFINE(ble_lock);
static struct sensor_ble_status diagnostics = {.state = "starting"};
static struct bt_conn *client;
static bool advertising;
static bool subscribed;
static __noinit char request[SENSOR_API_REQUEST_SIZE];
static size_t request_len;
/* Hold a connection reference until the worker finishes using the request buffer. */
static struct bt_conn *request_client;
K_SEM_DEFINE(ble_wake, 0, 1);

static const struct bt_gatt_attr *response_value;

/* Android scans for the advertised service UUID. Human-readable scanners show the name. */
static const struct bt_data advertisement[] = {
	BT_DATA_BYTES(BT_DATA_FLAGS, BT_LE_AD_GENERAL | BT_LE_AD_NO_BREDR),
	BT_DATA_BYTES(BT_DATA_UUID128_ALL, SERVICE_UUID),
};

static const struct bt_data scan_response[] = {
	BT_DATA(BT_DATA_NAME_COMPLETE, CONFIG_BT_DEVICE_NAME, sizeof(CONFIG_BT_DEVICE_NAME) - 1),
};

/* Compact weather packet for standalone test clients and the Android connection check. */
static bool encode_weather(uint8_t packet[WEATHER_SIZE])
{
	struct sensor_snapshot sample;

	if (!sensor_api_get_snapshot(&sample)) {
		return false;
	}

	packet[0] = WEATHER_VERSION;
	sys_put_le32((uint32_t)sample.sampled_ms, &packet[2]);
	if (sample.settings.disabled_sensors & BIT(APP_SENSOR_WEATHER)) {
		packet[1] = BIT(3);
		return true;
	}
	if (sample.weather_status == 0 && isfinite(sample.temperature_c)) {
		packet[1] |= BIT(0);
		sys_put_le16((uint16_t)(int16_t)lround(sample.temperature_c * 100), &packet[6]);
	}
	if (sample.weather_status == 0 && isfinite(sample.humidity_pct)) {
		packet[1] |= BIT(1);
		sys_put_le16((uint16_t)lround(sample.humidity_pct * 100), &packet[8]);
	}
	if (sample.pressure_status == 0 && isfinite(sample.pressure_pa)) {
		packet[1] |= BIT(2);
		sys_put_le32((uint32_t)lround(sample.pressure_pa), &packet[10]);
	}
	return true;
}

static ssize_t read_weather(struct bt_conn *conn, const struct bt_gatt_attr *attr,
			    void *buffer, uint16_t len, uint16_t offset)
{
	uint8_t packet[WEATHER_SIZE] = {0};

	if (!encode_weather(packet)) {
		return BT_GATT_ERR(BT_ATT_ERR_UNLIKELY);
	}
	return bt_gatt_attr_read(conn, attr, buffer, len, offset, packet, sizeof(packet));
}

/* Assemble a newline-terminated JSON request on the Bluetooth receive thread.
 * The worker handles the complete request because a command can wait on main().
 */
static ssize_t write_request(struct bt_conn *conn, const struct bt_gatt_attr *attr,
			     const void *buffer, uint16_t len, uint16_t offset, uint8_t flags)
{
	const uint8_t *bytes = buffer;
	bool complete = len > 0 && bytes[len - 1] == '\n';
	size_t data_len = len - complete;
	int result = len;

	if (offset || flags || !len) {
		return BT_GATT_ERR(BT_ATT_ERR_WRITE_REQ_REJECTED);
	}
	if (!bt_gatt_is_subscribed(conn, response_value, BT_GATT_CCC_NOTIFY)) {
		return BT_GATT_ERR(BT_ATT_ERR_CCC_IMPROPER_CONF);
	}
	k_mutex_lock(&ble_lock, K_FOREVER);
	if (client != conn || request_client) {
		result = BT_GATT_ERR(BT_ATT_ERR_WRITE_REQ_REJECTED);
	} else if (data_len > sizeof(request) - request_len || memchr(bytes, '\n', data_len)) {
		request_len = 0;
		result = BT_GATT_ERR(BT_ATT_ERR_INVALID_ATTRIBUTE_LEN);
	} else {
		memcpy(request + request_len, bytes, data_len);
		request_len += data_len;
		if (complete) {
			request_client = bt_conn_ref(conn);
			k_sem_give(&ble_wake);
		}
	}
	k_mutex_unlock(&ble_lock);
	return result;
}

/* Weather is available directly. The JSON request and reply subscription require encryption. */
BT_GATT_SERVICE_DEFINE(sensor_ble_service,
	BT_GATT_PRIMARY_SERVICE(BT_UUID_DECLARE_128(SERVICE_UUID)),
	BT_GATT_CHARACTERISTIC(BT_UUID_DECLARE_128(WEATHER_UUID),
			       BT_GATT_CHRC_READ | BT_GATT_CHRC_NOTIFY, BT_GATT_PERM_READ,
			       read_weather, NULL, NULL),
	BT_GATT_CCC(NULL, BT_GATT_PERM_READ | BT_GATT_PERM_WRITE),
	BT_GATT_CHARACTERISTIC(BT_UUID_DECLARE_128(REQUEST_UUID), BT_GATT_CHRC_WRITE,
			       BT_GATT_PERM_WRITE_ENCRYPT, NULL, write_request, NULL),
	BT_GATT_CHARACTERISTIC(BT_UUID_DECLARE_128(RESPONSE_UUID), BT_GATT_CHRC_NOTIFY,
			       BT_GATT_PERM_NONE, NULL, NULL, NULL),
	BT_GATT_CCC(NULL, BT_GATT_PERM_READ | BT_GATT_PERM_WRITE_ENCRYPT)
);

/* The characteristic value follows the service and characteristic declaration. */
static const struct bt_gatt_attr *const weather_value = &sensor_ble_service.attrs[2];
static const struct bt_gatt_attr *response_value = &sensor_ble_service.attrs[7];

static void connected(struct bt_conn *conn, uint8_t error)
{
	k_mutex_lock(&ble_lock, K_FOREVER);
	advertising = false;
	if (error == 0) {
		client = bt_conn_ref(conn);
		diagnostics.state = "connected";
	} else {
		diagnostics.state = "starting";
	}
	k_mutex_unlock(&ble_lock);

	if (error == 0) {
		LOG_INF("Client connected");
	} else {
		LOG_WRN("Connection failed (HCI 0x%02x)", error);
	}
}

static void disconnected(struct bt_conn *conn, uint8_t reason)
{
	k_mutex_lock(&ble_lock, K_FOREVER);
	if (client == conn) {
		client = NULL;
		subscribed = false;
		if (!request_client) {
			request_len = 0;
		}
		diagnostics.state = "starting";
		diagnostics.disconnect_reason = reason;
		bt_conn_unref(conn);
	}
	k_mutex_unlock(&ble_lock);
	LOG_INF("Client disconnected (HCI 0x%02x)", reason);
}

BT_CONN_CB_DEFINE(sensor_conn_callbacks) = {
	.connected = connected,
	.disconnected = disconnected,
};

static void start_advertising(void)
{
	int error = bt_le_adv_start(BT_LE_ADV_CONN_FAST_2, advertisement, ARRAY_SIZE(advertisement),
				    scan_response, ARRAY_SIZE(scan_response));

	k_mutex_lock(&ble_lock, K_FOREVER);
	if (error) {
		advertising = false;
		diagnostics.state = "advertising_error";
		diagnostics.last_error = error;
	}
	k_mutex_unlock(&ble_lock);
	if (error == 0) {
		LOG_INF("Advertising as %s", CONFIG_BT_DEVICE_NAME);
	} else {
		LOG_WRN("Advertising failed (%d), retrying", error);
	}
}

static void notify_weather(struct bt_conn *conn)
{
	bool enabled = bt_gatt_is_subscribed(conn, weather_value, BT_GATT_CCC_NOTIFY);
	bool dashboard = bt_gatt_is_subscribed(conn, response_value, BT_GATT_CCC_NOTIFY);

	k_mutex_lock(&ble_lock, K_FOREVER);
	if (client != conn) {
		k_mutex_unlock(&ble_lock);
		return;
	}
	if (enabled != subscribed) {
		LOG_INF("Weather notifications %s", enabled ? "enabled" : "disabled");
		subscribed = enabled;
	}
	diagnostics.state = subscribed || dashboard ? "streaming" : "connected";
	k_mutex_unlock(&ble_lock);

	uint8_t packet[WEATHER_SIZE] = {0};

	if (enabled && encode_weather(packet)) {
		int error = bt_gatt_notify(conn, weather_value, packet, sizeof(packet));

		k_mutex_lock(&ble_lock, K_FOREVER);
		if (error == 0) {
			diagnostics.notifications_queued++;
		} else {
			diagnostics.notify_errors++;
			diagnostics.last_error = error;
		}
		k_mutex_unlock(&ble_lock);
	}
}

static void reply_to_request(void)
{
	/* Reserve two bytes for the reply length before the UTF-8 JSON. */
	static __noinit uint8_t reply[SENSOR_API_RESPONSE_SIZE + 2];

	k_mutex_lock(&ble_lock, K_FOREVER);
	struct bt_conn *conn = request_client;
	bool active = conn && conn == client;
	size_t length = request_len;
	k_mutex_unlock(&ble_lock);
	if (!conn) {
		return;
	}

	int size = active ? sensor_api_reply(request, length, (char *)reply + 2, sizeof(reply) - 2) : 0;
	k_mutex_lock(&ble_lock, K_FOREVER);
	request_client = NULL;
	request_len = 0;
	k_mutex_unlock(&ble_lock);

	if (size > 0) {
		sys_put_le16(size, reply);
		size_t frame_size = size + 2;
		/* ATT notifications use three bytes for the opcode and attribute handle. */
		size_t payload = bt_gatt_get_mtu(conn) - 3;

		for (size_t offset = 0; offset < frame_size; offset += payload) {
			size_t count = MIN(payload, frame_size - offset);
			int error = bt_gatt_notify(conn, response_value, reply + offset, count);

			k_mutex_lock(&ble_lock, K_FOREVER);
			if (error) {
				diagnostics.notify_errors++;
				diagnostics.last_error = error;
			} else {
				diagnostics.notifications_queued++;
			}
			k_mutex_unlock(&ble_lock);
			if (error) {
				break;
			}
		}
	}
	bt_conn_unref(conn);
}

static void ble_worker(void *a, void *b, void *c)
{
	ARG_UNUSED(a);
	ARG_UNUSED(b);
	ARG_UNUSED(c);

	int error = bt_enable(NULL);

	if (error) {
		k_mutex_lock(&ble_lock, K_FOREVER);
		diagnostics.state = "init_error";
		diagnostics.last_error = error;
		k_mutex_unlock(&ble_lock);
		LOG_ERR("Bluetooth initialization failed (%d)", error);
		return;
	}

	/* Wake on a complete JSON request or when the next weather update is due. */
	int64_t next_weather = 0;
	for (;;) {
		reply_to_request();
		int64_t now = k_uptime_get();
		if (now < next_weather) {
			k_sem_take(&ble_wake, K_MSEC(next_weather - now));
			continue;
		}
		next_weather = now + 1000;
		k_mutex_lock(&ble_lock, K_FOREVER);
		struct bt_conn *conn = client ? bt_conn_ref(client) : NULL;
		bool start = conn == NULL && !advertising;

		if (start) {
			advertising = true;
			diagnostics.state = "advertising";
		}
		k_mutex_unlock(&ble_lock);

		if (start) {
			start_advertising();
		} else if (conn) {
			notify_weather(conn);
			bt_conn_unref(conn);
		}
	}
}

void sensor_ble_get_status(struct sensor_ble_status *status)
{
	k_mutex_lock(&ble_lock, K_FOREVER);
	*status = diagnostics;
	k_mutex_unlock(&ble_lock);
}

K_THREAD_DEFINE(sensor_ble, 4096, ble_worker, NULL, NULL, NULL, 9, 0, 0);
