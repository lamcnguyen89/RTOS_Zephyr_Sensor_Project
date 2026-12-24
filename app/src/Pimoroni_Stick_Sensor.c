/* Minimal polling support for the LTR559 optical sensor and the LSM6DS3TR-C
 * motion sensor on the Pimoroni Stick. These helpers turn register bytes
 * into values for main.c. Zephyr's BME280 driver handles the third sensor.
 */
#include <errno.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/util.h>

#include "Pimoroni_Stick_Sensor.h"

/* Zephyr 4.2 has no sensor driver for these two exact parts. An i2c_dt_spec
 * stores the bus handle and the device address from the overlay. The _dt
 * helpers use that pair to send each transaction to the correct chip.
 */
static const struct i2c_dt_spec light = I2C_DT_SPEC_GET(DT_NODELABEL(light_sensor));
static const struct i2c_dt_spec motion = I2C_DT_SPEC_GET(DT_NODELABEL(motion_sensor));

/* These constants are register addresses inside each chip. ALS is the
 * ambient light sensor. PS is the proximity sensor.
 */
enum ltr559_register {
	LTR559_ALS_CTRL = 0x80,
	LTR559_PS_CTRL = 0x81,
	LTR559_PS_LED = 0x82,
	LTR559_PS_PULSES = 0x83,
	LTR559_PS_RATE = 0x84,
	LTR559_ALS_RATE = 0x85,
	LTR559_PART_ID = 0x86,
	LTR559_ALS_DATA = 0x88,
	LTR559_STATUS = 0x8c,
	LTR559_PS_DATA = 0x8d,
	LTR559_INTERRUPT = 0x8f,
};

enum lsm6ds3tr_register {
	LSM6DS3TR_INT2_CTRL = 0x0e,
	LSM6DS3TR_WHO_AM_I = 0x0f,
	LSM6DS3TR_CTRL1_XL = 0x10,
	LSM6DS3TR_CTRL2_G = 0x11,
	LSM6DS3TR_CTRL3_C = 0x12,
	LSM6DS3TR_CTRL10_C = 0x19,
	LSM6DS3TR_OUTX_L_G = 0x22,
	LSM6DS3TR_STEP_COUNTER_L = 0x4b,
};

int ltr559_init(void)
{
	uint8_t id;
	/* Write the settings in order. Configure both channels while they are
	 * in standby, then enable conversions with the last two writes.
	 */
	const struct {
		uint8_t reg;
		uint8_t value;
	} settings[] = {
		{LTR559_ALS_CTRL, 0x00},  /* Put both channels in standby for setup. */
		{LTR559_PS_CTRL, 0x00},
		{LTR559_INTERRUPT, 0x00}, /* Poll over I2C with no interrupt wire. */
		{LTR559_PS_LED, 0x1b},    /* 50 mA, 100% duty cycle, 30 kHz. */
		{LTR559_PS_PULSES, 0x01},
		{LTR559_PS_RATE, 0x02},   /* 100 ms measurement period. */
		{LTR559_ALS_RATE, 0x01},  /* 100 ms integration and measurement period. */
		{LTR559_PS_CTRL, 0x23},   /* Active with saturation indication. */
		{LTR559_ALS_CTRL, 0x01},  /* Active at 1x gain. */
	};

	if (!i2c_is_ready_dt(&light)) {
		return -ENODEV;
	}
	int ret = i2c_reg_read_byte_dt(&light, LTR559_PART_ID, &id);

	if (ret < 0) {
		return ret;
	}
	/* The upper nibble is the part number. The lower nibble is the revision. */
	if ((id >> 4) != 0x09) {
		return -ENODEV;
	}

	for (size_t i = 0; i < ARRAY_SIZE(settings); i++) {
		ret = i2c_reg_write_byte_dt(&light, settings[i].reg, settings[i].value);
		if (ret < 0) {
			return ret;
		}
	}
	return 0;
}

static double calculate_lux(uint16_t ch0, uint16_t ch1)
{
	/* Ch0 measures visible and infrared light. Ch1 measures infrared.
	 * Pimoroni's formula chooses coefficients using the infrared share,
	 * ch1 / (ch0 + ch1). Compare scaled integers to avoid dividing by
	 * zero in darkness. The coefficients below assume 1x gain and 100 ms.
	 */
	uint32_t sum = (uint32_t)ch0 + ch1;
	uint32_t ir = 100U * ch1;

	if (ir < 45U * sum) {
		return 1.7743 * ch0 + 1.1059 * ch1;
	}
	if (ir < 64U * sum) {
		return 4.2785 * ch0 - 1.9548 * ch1;
	}
	if (ir < 85U * sum) {
		return 0.5926 * ch0 + 0.1185 * ch1;
	}
	return 0.0;
}

int ltr559_read(struct optical_reading *reading)
{
	uint8_t status;
	uint8_t als[4];
	uint8_t proximity[2];
	int ret = i2c_reg_read_byte_dt(&light, LTR559_STATUS, &status);

	/* Read the ALS status first, then read each contiguous data block.
	 * Stop on an I2C error before publishing a partial result.
	 */
	if (ret < 0) {
		return ret;
	}
	ret = i2c_burst_read_dt(&light, LTR559_ALS_DATA, als, sizeof(als));
	if (ret < 0) {
		return ret;
	}
	ret = i2c_burst_read_dt(&light, LTR559_PS_DATA, proximity, sizeof(proximity));
	if (ret < 0) {
		return ret;
	}

	/* The hardware sends channel 1 first, followed by channel 0. Each
	 * channel is little endian, which puts the low byte first on the bus.
	 */
	uint16_t ch1 = sys_get_le16(&als[0]);
	uint16_t ch0 = sys_get_le16(&als[2]);

	/* ALS status bit 7 flags invalid data. A full-scale channel is also
	 * treated as invalid for lux. Proximity uses its own saturation flag
	 * in the high byte, with the measurement in the low 11 bits.
	 */
	reading->light_valid = !(status & BIT(7)) && ch0 != UINT16_MAX && ch1 != UINT16_MAX;
	reading->lux = calculate_lux(ch0, ch1);
	reading->proximity_saturated = (proximity[1] & BIT(7)) != 0;
	reading->proximity = sys_get_le16(proximity) & BIT_MASK(11);
	return 0;
}

int lsm6ds3tr_init(void)
{
	uint8_t id;

	if (!i2c_is_ready_dt(&motion)) {
		return -ENODEV;
	}
	/* WHO_AM_I is the chip's identification register. Its expected value
	 * happens to equal the board's I2C address for this sensor.
	 */
	int ret = i2c_reg_read_byte_dt(&motion, LSM6DS3TR_WHO_AM_I, &id);

	if (ret < 0) {
		return ret;
	}
	if (id != 0x6a) {
		return -ENODEV;
	}

	/* Block data update (bit 6) keeps an axis stable while both bytes are
	 * read. Auto-increment (bit 2) advances the register address so the
	 * six axes can be read in one transfer.
	 */
	ret = i2c_reg_write_byte_dt(&motion, LSM6DS3TR_CTRL3_C, BIT(6) | BIT(2));
	if (ret < 0) {
		return ret;
	}
	ret = i2c_reg_write_byte_dt(&motion, LSM6DS3TR_CTRL1_XL, 0x30); /* 52 Hz, +/-2 g */
	if (ret < 0) {
		return ret;
	}
	ret = i2c_reg_write_byte_dt(&motion, LSM6DS3TR_CTRL2_G, 0x30); /* 52 Hz, +/-250 dps */
	return ret < 0 ? ret : lsm6ds3tr_set_pedometer(false);
}

int lsm6ds3tr_read(struct motion_reading *reading)
{
	/* The twelve bytes are gyro X/Y/Z followed by accel X/Y/Z. Each axis
	 * is a signed 16-bit count with the low byte first.
	 */
	uint8_t axes[12];
	int ret = i2c_burst_read_dt(&motion, LSM6DS3TR_OUTX_L_G, axes, sizeof(axes));

	if (ret < 0) {
		return ret;
	}

	for (size_t axis = 0; axis < 3; axis++) {
		int16_t gyro = (int16_t)sys_get_le16(&axes[2 * axis]);
		int16_t accel = (int16_t)sys_get_le16(&axes[6 + 2 * axis]);

		/* Scale factors match the configured ranges. Gyro counts are
		 * 8.75 millidegrees/s each and accel counts are 0.061 millig each.
		 */
		reading->gyro_dps[axis] = gyro * 0.00875;
		reading->accel_g[axis] = accel * 0.000061;
	}
	return 0;
}

int lsm6ds3tr_set_pedometer(bool enabled)
{
	const uint8_t counter_rollover = BIT(6);
	const uint8_t pedometer_functions = BIT(4) | BIT(2);

	if (enabled) {
		/* Enable overflow routing so the counter wraps to zero. */
		int ret = i2c_reg_update_byte_dt(&motion, LSM6DS3TR_INT2_CTRL,
						counter_rollover, counter_rollover);

		if (ret < 0) {
			return ret;
		}
	}
	return i2c_reg_update_byte_dt(&motion, LSM6DS3TR_CTRL10_C, pedometer_functions,
				      enabled ? pedometer_functions : 0);
}

int lsm6ds3tr_read_steps(uint16_t *steps)
{
	uint8_t counter[2];
	int ret = i2c_burst_read_dt(&motion, LSM6DS3TR_STEP_COUNTER_L, counter, sizeof(counter));

	if (ret == 0) {
		*steps = sys_get_le16(counter);
	}
	return ret;
}
