#include "sensor_api.h"

#include <string.h>
#include <strings.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/dhcpv4_server.h>
#include <zephyr/net/http/server.h>
#include <zephyr/net/http/service.h>
#include <zephyr/net/wifi_mgmt.h>
#include <zephyr/random/random.h>
#include <zephyr/sys/util.h>

LOG_MODULE_REGISTER(sensor_wifi);

#define HOTSPOT_SSID "Sensor-ESP32"
#define HOTSPOT_ADDRESS "192.168.4.1"
#define PASSWORD_LENGTH (sizeof(CONFIG_SENSOR_WIFI_PASSWORD) - 1)

BUILD_ASSERT(PASSWORD_LENGTH == 0 || (PASSWORD_LENGTH >= 8 && PASSWORD_LENGTH <= 63),
	     "CONFIG_SENSOR_WIFI_PASSWORD must be empty or contain 8 to 63 characters");

HTTP_SERVER_REGISTER_HEADER_CAPTURE(sensor_content_type, "Content-Type");

static int api_http(struct http_client_ctx *client, enum http_data_status status,
		    const struct http_request_ctx *request, struct http_response_ctx *response,
		    void *user_data)
{
	ARG_UNUSED(user_data);
	/* Zephyr gives one client at a time this resource. Fill the scratch buffers
	 * from the current HTTP transaction before passing them to the shared API.
	 */
	static __noinit char incoming[SENSOR_API_REQUEST_SIZE + 1];
	static __noinit char reply[SENSOR_API_RESPONSE_SIZE];
	static size_t size;
	static bool too_large;
	static bool json_content;
	static const struct http_header headers[] = {
		{"Content-Type", "application/json"},
		{"Cache-Control", "no-store"},
	};

	if (status == HTTP_SERVER_DATA_ABORTED) {
		size = 0;
		too_large = false;
		json_content = false;
		return 0;
	}
	for (size_t i = 0; i < request->header_count; i++) {
		const struct http_header *header = &request->headers[i];

		if (strcasecmp(header->name, "Content-Type") == 0) {
			json_content = strcasecmp(header->value, "application/json") == 0;
		}
	}
	if (request->data_len > SENSOR_API_REQUEST_SIZE - size) {
		too_large = true;
	} else if (request->data_len != 0 && !too_large) {
		memcpy(incoming + size, request->data, request->data_len);
		size += request->data_len;
	}
	if (status != HTTP_SERVER_DATA_FINAL) {
		return 0;
	}

	response->status = HTTP_200_OK;
	if (too_large) {
		response->status = HTTP_413_PAYLOAD_TOO_LARGE;
	} else if (client->method == HTTP_GET) {
		/* A dashboard poll without a body reads the full sensor snapshot. */
		const char state[] = "{\"v\":1,\"id\":0,\"op\":\"get_state\"}";

		memcpy(incoming, state, sizeof(state));
		size = sizeof(state) - 1;
	} else if (!json_content) {
		response->status = HTTP_415_UNSUPPORTED_MEDIA_TYPE;
	}

	int length = 0;

	if (response->status == HTTP_200_OK) {
		incoming[size] = '\0';
		length = sensor_api_reply(incoming, size, reply, sizeof(reply));
		if (length < 0) {
			response->status = HTTP_500_INTERNAL_SERVER_ERROR;
		}
	}
	size = 0;
	too_large = false;
	json_content = false;

	response->headers = headers;
	response->header_count = ARRAY_SIZE(headers);
	if (length > 0) {
		response->body = (const uint8_t *)reply;
		response->body_len = length;
	}
	response->final_chunk = true;
	return 0;
}

static uint16_t http_port = 80;
HTTP_SERVICE_DEFINE(sensor_service, HOTSPOT_ADDRESS, &http_port, 2, 2, NULL, NULL);

static struct http_resource_detail_dynamic api_resource = {
	.common = {
		.type = HTTP_RESOURCE_TYPE_DYNAMIC,
		.bitmask_of_supported_http_methods = BIT(HTTP_GET) | BIT(HTTP_POST),
		.content_type = "application/json",
	},
	.cb = api_http,
};
HTTP_RESOURCE_DEFINE(sensor_api_resource, sensor_service, "/api/v1", &api_resource);

/* Serve compressed assets directly from flash. All dependencies are local. */
static const uint8_t dashboard_html[] = {
#include "sensor_index.html.gz.inc"
};
static const uint8_t dashboard_css[] = {
#include "sensor_dashboard.css.gz.inc"
};
static const uint8_t dashboard_js[] = {
#include "sensor_dashboard.js.gz.inc"
};
static const uint8_t dashboard_font[] = {
#include "sensor_pixelify-sans.woff2.gz.inc"
};
static const uint8_t dashboard_icon[] = {
#include "sensor_favicon.ico.gz.inc"
};

#define DASHBOARD_RESOURCE(name, path, mime, bytes)                                                \
	static struct http_resource_detail_static name##_detail = {                               \
		.common = {                                                                       \
			.type = HTTP_RESOURCE_TYPE_STATIC,                                        \
			.bitmask_of_supported_http_methods = BIT(HTTP_GET),                        \
			.content_type = mime,                                                      \
			.content_encoding = "gzip",                                               \
		},                                                                                \
		.static_data = bytes,                                                             \
		.static_data_len = sizeof(bytes),                                                 \
	};                                                                                        \
	HTTP_RESOURCE_DEFINE(name, sensor_service, path, &name##_detail)

DASHBOARD_RESOURCE(sensor_dashboard, "/", "text/html; charset=utf-8", dashboard_html);
DASHBOARD_RESOURCE(sensor_styles, "/dashboard.css", "text/css; charset=utf-8", dashboard_css);
DASHBOARD_RESOURCE(sensor_scripts, "/dashboard.js", "text/javascript; charset=utf-8", dashboard_js);
DASHBOARD_RESOURCE(sensor_font, "/pixelify-sans.woff2", "font/woff2", dashboard_font);
DASHBOARD_RESOURCE(sensor_icon, "/favicon.ico", "image/x-icon", dashboard_icon);

static struct net_mgmt_event_callback hotspot_events;

static void hotspot_event(struct net_mgmt_event_callback *callback, uint64_t event,
			  struct net_if *iface)
{
	ARG_UNUSED(callback);
	if (iface != net_if_get_wifi_sap()) {
		return;
	}
	switch (event) {
	case NET_EVENT_WIFI_AP_STA_CONNECTED:
		LOG_INF("A client joined the hotspot");
		break;
	case NET_EVENT_WIFI_AP_STA_DISCONNECTED:
		LOG_INF("A client left the hotspot");
		break;
	case NET_EVENT_WIFI_AP_DISABLE_RESULT:
		LOG_WRN("The hotspot stopped");
		break;
	default:
		break;
	}
}

static int hotspot_start(void)
{
	struct net_if *iface = net_if_get_wifi_sap();
	struct in_addr address, mask, pool;
	static char generated_password[25];
	const char *password = CONFIG_SENSOR_WIFI_PASSWORD;
	int ret;

	if (iface == NULL) {
		return -ENODEV;
	}
	if (PASSWORD_LENGTH == 0) {
		uint8_t random[12];

		ret = sys_csrand_get(random, sizeof(random));
		if (ret < 0) {
			return ret;
		}
		bin2hex(random, sizeof(random), generated_password, sizeof(generated_password));
		password = generated_password;
	} else {
		for (const unsigned char *character = (const unsigned char *)password;
		     *character != '\0'; character++) {
			if (*character < 0x20 || *character > 0x7e) {
				LOG_ERR("CONFIG_SENSOR_WIFI_PASSWORD must use printable ASCII");
				return -EINVAL;
			}
		}
	}

	net_addr_pton(AF_INET, HOTSPOT_ADDRESS, &address);
	net_addr_pton(AF_INET, "255.255.255.0", &mask);
	net_addr_pton(AF_INET, "192.168.4.10", &pool);
	if (net_if_ipv4_addr_add(iface, &address, NET_ADDR_MANUAL, 0) == NULL ||
	    !net_if_ipv4_set_netmask_by_addr(iface, &address, &mask)) {
		return -EADDRNOTAVAIL;
	}

	/* DHCP advertises the AP as the gateway for its local subnet. */
	net_if_ipv4_set_gw(iface, &address);
	net_mgmt_init_event_callback(&hotspot_events, hotspot_event,
				     NET_EVENT_WIFI_AP_STA_CONNECTED |
				     NET_EVENT_WIFI_AP_STA_DISCONNECTED |
				     NET_EVENT_WIFI_AP_DISABLE_RESULT);
	net_mgmt_add_event_callback(&hotspot_events);

	struct wifi_connect_req_params access_point = {
		.ssid = (const uint8_t *)HOTSPOT_SSID,
		.ssid_length = sizeof(HOTSPOT_SSID) - 1,
		.psk = (const uint8_t *)password,
		.psk_length = strlen(password),
		.security = WIFI_SECURITY_TYPE_PSK,
		.channel = 6,
		.band = WIFI_FREQ_BAND_2_4_GHZ,
	};

	ret = net_mgmt(NET_REQUEST_WIFI_AP_ENABLE, iface, &access_point, sizeof(access_point));
	if (ret < 0) {
		return ret;
	}
	ret = net_dhcpv4_server_start(iface, &pool);
	if (ret < 0) {
		return ret;
	}
	ret = http_server_start();
	if (ret < 0) {
		return ret;
	}
	if (PASSWORD_LENGTH == 0) {
		LOG_INF("Hotspot %s password %s", HOTSPOT_SSID, password);
	} else {
		LOG_INF("Hotspot %s is using the configured password", HOTSPOT_SSID);
	}
	LOG_INF("Dashboard http://" CONFIG_NET_HOSTNAME ".local/ or http://" HOTSPOT_ADDRESS "/");
	return 0;
}

static void wifi_worker(void *a, void *b, void *c)
{
	ARG_UNUSED(a);
	ARG_UNUSED(b);
	ARG_UNUSED(c);
	int ret = hotspot_start();

	if (ret < 0) {
		LOG_ERR("Sensor hotspot could not start (%d)", ret);
	}
}

K_THREAD_DEFINE(sensor_wifi, 4096, wifi_worker, NULL, NULL, NULL, 9, 0, 1500);
