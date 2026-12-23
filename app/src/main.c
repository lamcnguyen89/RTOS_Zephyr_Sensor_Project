/* Application entry point. Show sensor readings and Bonnet control presses
 * on the OLED and serial console.
 */
#include <errno.h>
#include <zephyr/display/cfb.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/input/input.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/util.h>

#include "stick_sensors.h"

LOG_MODULE_REGISTER(sensor_display, LOG_LEVEL_INF);

/* Four 16-pixel text rows fit in the 64-pixel panel: a title and three values.
 * Eight refreshes at 500 ms give each page roughly four seconds on screen.
 */
#define FONT_WIDTH 10
#define FONT_HEIGHT 16
#define SCREEN_WIDTH 128
#define REFRESH_MS 500
#define FRAMES_PER_PAGE 8
#define INPUT_MESSAGE_MS 2000

/* Get handles for devices Zephyr creates from the board overlay. The chosen
 * display points at the OLED, and the weather node uses the BME280 driver.
 */
static const struct device *const oled = DEVICE_DT_GET(DT_CHOSEN(zephyr_display));
static const struct device *const weather = DEVICE_DT_GET(DT_NODELABEL(weather));

/* The enum order is also the order in which the screens appear. PAGE_COUNT
 * sizes tables indexed by page and tells the refresh loop when to wrap.
 */
enum page {
	WEATHER,
	LIGHT,
	ACCEL,
	GYRO,
	PAGE_COUNT,
};

static const char *const title[PAGE_COUNT] = {
	[WEATHER] = "Environment",
	[LIGHT] = "Light & prox",
	[ACCEL] = "Accel (g)",
	[GYRO] = "Gyro (deg/s)",
};

/* Each value row holds up to 12 characters plus the terminating null byte. */
typedef char page_rows[3][SCREEN_WIDTH / FONT_WIDTH + 1];

struct bonnet_message {
	uint16_t key;
	const char *rows[3];
};

/* The 10-pixel font fits 12 characters on a line. Split longer labels so
 * the complete message is legible on the 128-pixel screen.
 */
static const struct bonnet_message bonnet_messages[] = {
	{INPUT_KEY_A, {"A Button", "Pressed"}},
	{INPUT_KEY_B, {"B Button", "Pressed"}},
	{INPUT_KEY_UP, {"Joystick", "Up"}},
	{INPUT_KEY_DOWN, {"Joystick", "Down"}},
	{INPUT_KEY_LEFT, {"Joystick", "Left"}},
	{INPUT_KEY_RIGHT, {"Joystick", "Right"}},
	{INPUT_KEY_ENTER, {"Joystick", "Center"}},
};

K_MSGQ_DEFINE(bonnet_presses, sizeof(const struct bonnet_message *), 8, 1);

static void bonnet_input_cb(struct input_event *event, void *user_data)
{
	ARG_UNUSED(user_data);

	/* gpio-keys debounces the switches. Use only press events, and hand
	 * them to main() so a single thread owns the framebuffer and OLED.
	 */
	if (event->type != INPUT_EV_KEY || event->value != 1) {
		return;
	}
	for (size_t i = 0; i < ARRAY_SIZE(bonnet_messages); i++) {
		if (bonnet_messages[i].key == event->code) {
			const struct bonnet_message *message = &bonnet_messages[i];

			k_msgq_put(&bonnet_presses, &message, K_NO_WAIT);
			return;
		}
	}
}

/* Listen to the Bonnet's keys only. The ESP32 BOOT button is a separate device. */
INPUT_CALLBACK_DEFINE(DEVICE_DT_GET(DT_NODELABEL(bonnet_buttons)), bonnet_input_cb, NULL);

static int init_display(void)
{
	/* Zephyr initialized the SSD1306 before main. Set up the app's separate
	 * RAM buffer, then select the font by size so the layout fits the screen.
	 */
	if (!device_is_ready(oled)) {
		return -ENODEV;
	}
	int ret = cfb_framebuffer_init(oled);

	if (ret < 0) {
		return ret;
	}
	for (int i = 0; i < cfb_get_numof_fonts(oled); i++) {
		uint8_t width, height;

		ret = cfb_get_font_size(oled, i, &width, &height);
		if (ret == 0 && width == FONT_WIDTH && height == FONT_HEIGHT) {
			return cfb_framebuffer_set_font(oled, i);
		}
	}
	return -ENOENT;
}

static int read_weather(page_rows rows)
{
	/* Fetch once, then get three channels from that same BME280 sample.
	 * Keep the display formats in the same order as the channels.
	 */
	struct sensor_value value;
	const enum sensor_channel channels[] = {
		SENSOR_CHAN_AMBIENT_TEMP, SENSOR_CHAN_HUMIDITY, SENSOR_CHAN_PRESS,
	};
	const char *const formats[] = {"T %6.1f C", "H %6.1f %%", "P %6.1f hPa"};
	int ret = sensor_sample_fetch(weather);

	if (ret < 0) {
		return ret;
	}
	for (size_t i = 0; i < ARRAY_SIZE(channels); i++) {
		ret = sensor_channel_get(weather, channels[i], &value);
		if (ret < 0) {
			return ret;
		}
		/* Zephyr reports pressure in kPa. Each kPa is 10 hPa. Convert the
		 * sensor_value to a double for formatting with one decimal place.
		 */
		double scale = channels[i] == SENSOR_CHAN_PRESS ? 10.0 : 1.0;

		snprintk(rows[i], sizeof(rows[i]), formats[i], sensor_value_to_double(&value) * scale);
	}
	return 0;
}

static int read_light(page_rows rows)
{
	struct optical_reading reading;
	int ret = ltr559_read(&reading);

	if (ret < 0) {
		return ret;
	}
	/* Validity is separate for light and proximity. A saturated proximity
	 * reading still permits displaying lux if the light channels are valid.
	 */
	if (reading.light_valid) {
		snprintk(rows[0], sizeof(rows[0]), "%7.1f lx", reading.lux);
	} else {
		snprintk(rows[0], sizeof(rows[0]), "Lux invalid");
	}
	snprintk(rows[1], sizeof(rows[1]), "Proximity");
	if (reading.proximity_saturated) {
		snprintk(rows[2], sizeof(rows[2]), "Saturated");
	} else {
		snprintk(rows[2], sizeof(rows[2]), "%4u / 2047", (unsigned int)reading.proximity);
	}
	return 0;
}

static int read_motion(enum page page, page_rows rows)
{
	struct motion_reading reading;
	int ret = lsm6ds3tr_read(&reading);

	if (ret < 0) {
		return ret;
	}
	/* A single device supplies both sets of axes. Pick the values and
	 * precision for the current page. Its title already carries the units.
	 */
	const double *values = page == ACCEL ? reading.accel_g : reading.gyro_dps;
	const char *format = page == ACCEL ? "%c %7.2f" : "%c %7.1f";

	for (size_t i = 0; i < 3; i++) {
		snprintk(rows[i], sizeof(rows[i]), format, "XYZ"[i], values[i]);
	}
	return 0;
}

static int read_page(enum page page, page_rows rows)
{
	/* Sample the sensor used by the visible page on this refresh. */
	switch (page) {
	case WEATHER:
		return read_weather(rows);
	case LIGHT:
		return read_light(rows);
	case ACCEL:
	case GYRO:
		return read_motion(page, rows);
	default:
		return -EINVAL;
	}
}

static void draw_screen(const char *heading, const char *const rows[3], int *previous_error)
{
	/* Clear and draw in RAM first. Inverting the title band puts dark text
	 * on a bright background. Finalize sends the completed frame over I2C.
	 */
	cfb_framebuffer_clear(oled, false);
	cfb_draw_text(oled, heading, 4, 0);
	cfb_invert_area(oled, 0, 0, SCREEN_WIDTH, FONT_HEIGHT);
	for (size_t i = 0; i < 3; i++) {
		if (rows[i] != NULL) {
			cfb_draw_text(oled, rows[i], 4, (i + 1) * FONT_HEIGHT);
		}
	}

	/* Track OLED write errors separately so a failed draw does not stop
	 * sensor reads or prevent the next screen update from trying again.
	 */
	int ret = cfb_framebuffer_finalize(oled);

	if (ret < 0 && ret != *previous_error) {
		LOG_ERR("OLED write failed (%d)", ret);
	}
	*previous_error = ret;
}

int main(void)
{
	int display_status = init_display();

	if (display_status < 0) {
		LOG_ERR("OLED at 0x3c unavailable (%d). Readings will appear on serial.",
			display_status);
	}
	if (!device_is_ready(DEVICE_DT_GET(DT_NODELABEL(bonnet_buttons)))) {
		LOG_ERR("Bonnet GPIO keys unavailable");
	}

	/* Wait until 100 ms after boot so the LTR559 has time to power up.
	 * Zephyr initializes the BME280. The two register-based sensors need
	 * explicit initialization here. Accel and Gyro share one result.
	 */
	k_sleep(K_TIMEOUT_ABS_MS(100));
	int light_status = ltr559_init();
	int motion_status = lsm6ds3tr_init();
	const int sensor_status[PAGE_COUNT] = {
		[WEATHER] = device_is_ready(weather) ? 0 : -ENODEV,
		[LIGHT] = light_status,
		[ACCEL] = motion_status,
		[GYRO] = motion_status,
	};
	int previous_error[PAGE_COUNT] = {0};
	int previous_display_error = 0;
	int64_t show_input_until = 0;

	/* Let the first optical and motion conversions finish. */
	k_msleep(250);
	/* Divide the frame index by FRAMES_PER_PAGE to get the active page.
	 * The modulo in the loop increment returns to the first page after Gyro.
	 */
	for (unsigned int frame = 0; ; frame = (frame + 1) % (PAGE_COUNT * FRAMES_PER_PAGE)) {
		/* Set the deadline before reading and drawing so their execution
		 * time counts toward the 500 ms refresh interval.
		 */
		int64_t next_refresh = k_uptime_get() + REFRESH_MS;
		enum page page = frame / FRAMES_PER_PAGE;
		page_rows rows = {0};
		int ret = sensor_status[page];

		/* A failed initialization marks this page unavailable until reboot.
		 * A failed sample on an initialized sensor can retry next refresh.
		 */
		if (ret == 0) {
			ret = read_page(page, rows);
		}
		if (ret < 0) {
			/* A read might fail after filling some rows. Replace partial
			 * values with an error and log only when the error changes.
			 */
			snprintk(rows[0], sizeof(rows[0]), "Sensor error");
			rows[1][0] = '\0';
			rows[2][0] = '\0';
			if (ret != previous_error[page]) {
				LOG_ERR("%s sensor failed (%d)", title[page], ret);
			}
		} else if (frame % FRAMES_PER_PAGE == 0) {
			/* Log readings on the first refresh of each page if the read
			 * succeeds. The serial path also works without the OLED.
			 */
			LOG_INF("%s | %s | %s | %s", title[page], rows[0], rows[1], rows[2]);
		}
		previous_error[page] = ret;

		/* Sampling and the page timer keep running while the input
		 * message has the screen. The next refresh restores the readings.
		 */
		if (display_status == 0 && k_uptime_get() >= show_input_until) {
			const char *lines[] = {rows[0], rows[1], rows[2]};

			draw_screen(title[page], lines, &previous_display_error);
		}

		/* Wait for input or the refresh deadline, whichever comes first.
		 * A new press replaces the message and starts its hold time again.
		 */
		const struct bonnet_message *message;

		while (k_uptime_get() < next_refresh &&
		       k_msgq_get(&bonnet_presses, &message, K_TIMEOUT_ABS_MS(next_refresh)) == 0) {
			LOG_INF("%s %s", message->rows[0], message->rows[1]);
			if (display_status == 0) {
				draw_screen("Bonnet input", message->rows, &previous_display_error);
				show_input_until = k_uptime_get() + INPUT_MESSAGE_MS;
			}
		}
	}
}
