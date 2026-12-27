#include <errno.h>
#include <stddef.h>
#include <string.h>
#include <zephyr/fs/fs.h>
#include <zephyr/fs/littlefs.h>
#include <zephyr/settings/settings.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/util.h>

#include "app_settings.h"
#include "walking.h"

#define SETTINGS_MOUNT "/prefs"
#define SETTINGS_FILE SETTINGS_MOUNT "/settings.bin"
#define SETTINGS_TEMP SETTINGS_MOUNT "/settings.tmp"
#define LEGACY_KEY "display/preferences-v1"
#define SETTINGS_PARTITION_ID FIXED_PARTITION_ID(app_settings_partition)

/* Versioned, byte-aligned file with little-endian signed calibration values. */
struct settings_record_v1 {
	uint8_t version[4];
	struct display_preferences display;
	uint8_t offsets[2][4];
	uint8_t radii[2][4];
};

struct settings_record {
	struct settings_record_v1 base;
	uint8_t utc_offset_minutes[2];
	uint8_t twelve_hour;
	uint8_t declination_minutes[2];
	uint8_t disabled_sensors;
	uint8_t tilt_offsets[3][4];
	uint8_t tilt_radii[3][4];
	uint8_t walking_step_cm;
	uint8_t fusion_units[FUSION_TOOL_COUNT];
	uint8_t altitude_pressure_cpa[4];
	uint8_t altitude_reference_cpa[4];
	uint8_t altitude_cm[4];
};

#define SETTINGS_V2_SIZE offsetof(struct settings_record, declination_minutes)
#define SETTINGS_V3_SIZE offsetof(struct settings_record, disabled_sensors)
#define SETTINGS_V4_SIZE offsetof(struct settings_record, tilt_offsets)
#define SETTINGS_V5_SIZE offsetof(struct settings_record, walking_step_cm)
#define SETTINGS_V6_SIZE offsetof(struct settings_record, fusion_units)
#define SETTINGS_V7_SIZE offsetof(struct settings_record, altitude_pressure_cpa)

static const uint8_t file_version_v1[] = {'S', 'D', 'S', 1};
static const uint8_t file_version_v2[] = {'S', 'D', 'S', 2};
static const uint8_t file_version_v3[] = {'S', 'D', 'S', 3};
static const uint8_t file_version_v4[] = {'S', 'D', 'S', 4};
static const uint8_t file_version_v5[] = {'S', 'D', 'S', 5};
static const uint8_t file_version_v6[] = {'S', 'D', 'S', 6};
static const uint8_t file_version_v7[] = {'S', 'D', 'S', 7};
static const uint8_t file_version[] = {'S', 'D', 'S', 8};
static const struct app_preferences defaults = {
	.display = {.data_view = MENU_ENVIRONMENT, .environment_page = WEATHER, .gps_page = GPS_POSITION},
	.walking_step_cm = WALK_STEP_DEFAULT_CM,
};

FS_LITTLEFS_DECLARE_DEFAULT_CONFIG(settings_lfs);
static struct fs_mount_t settings_mount = {
	.type = FS_LITTLEFS,
	.fs_data = &settings_lfs,
	.storage_dev = (void *)SETTINGS_PARTITION_ID,
	.mnt_point = SETTINGS_MOUNT,
	.flags = FS_MOUNT_FLAG_NO_FORMAT,
};

static bool mounted;
static bool legacy_ready;
static struct settings_record last_saved;

static int format_and_mount(void)
{
	int ret = fs_mkfs(FS_LITTLEFS, SETTINGS_PARTITION_ID, &settings_lfs, 0);

	return ret < 0 ? ret : fs_mount(&settings_mount);
}

static int mount_settings(void)
{
	const struct flash_area *area;
	int ret = flash_area_open(SETTINGS_PARTITION_ID, &area);

	if (ret < 0) {
		return ret;
	}
	uint8_t block[256], erased_block[sizeof(block)];

	memset(erased_block, flash_area_erased_val(area), sizeof(erased_block));

	/* A blank partition needs formatting on first boot. Keep existing data if
	 * a later mount fails, for example when a flash read fails transiently.
	 */
	for (size_t offset = 0; offset < area->fa_size; offset += sizeof(block)) {
		size_t size = MIN(sizeof(block), area->fa_size - offset);

		ret = flash_area_read(area, offset, block, size);
		if (ret < 0 || memcmp(block, erased_block, size) != 0) {
			flash_area_close(area);
			return ret < 0 ? ret : fs_mount(&settings_mount);
		}
	}
	flash_area_close(area);
	return format_and_mount();
}

double app_altitude_reference_pa(const struct app_preferences *preferences)
{
	uint32_t reference = preferences->altitude.reference_cpa;

	return reference ? reference / 100.0 : CONFIG_SENSOR_DISPLAY_SEA_LEVEL_PRESSURE_PA;
}

static struct settings_record encode(const struct app_preferences *preferences)
{
	struct settings_record record = {
		.base.display = preferences->display,
		.twelve_hour = preferences->time.twelve_hour,
		.disabled_sensors = preferences->disabled_sensors,
		.walking_step_cm = preferences->walking_step_cm,
	};

	memcpy(record.base.version, file_version, sizeof(file_version));
	memcpy(record.fusion_units, preferences->fusion_units, sizeof(record.fusion_units));
	for (size_t axis = 0; axis < 2; axis++) {
		sys_put_le32((uint32_t)preferences->compass.offset[axis], record.base.offsets[axis]);
		sys_put_le32((uint32_t)preferences->compass.radius[axis], record.base.radii[axis]);
	}
	for (size_t axis = 0; axis < 3; axis++) {
		sys_put_le32((uint32_t)preferences->tilt_compass.offset[axis], record.tilt_offsets[axis]);
		sys_put_le32((uint32_t)preferences->tilt_compass.radius[axis], record.tilt_radii[axis]);
	}
	sys_put_le16((uint16_t)preferences->time.utc_offset_minutes, record.utc_offset_minutes);
	sys_put_le16((uint16_t)preferences->declination_minutes, record.declination_minutes);
	sys_put_le32(preferences->altitude.pressure_cpa, record.altitude_pressure_cpa);
	sys_put_le32(preferences->altitude.reference_cpa, record.altitude_reference_cpa);
	sys_put_le32((uint32_t)preferences->altitude.altitude_cm, record.altitude_cm);
	return record;
}

static bool display_valid(const struct display_preferences *display)
{
	return (display->data_view <= MENU_GPS_COMPASS || display->data_view == MENU_TIME ||
		display->data_view == MENU_SENSOR_FUSION) &&
	       display->environment_page < GPS_POSITION &&
	       display->gps_page >= GPS_POSITION && display->gps_page < PAGE_COUNT &&
	       display->inverted <= 1;
}

int app_settings_save(const struct app_preferences *preferences)
{
	if (!mounted) {
		return -ENODEV;
	}
	struct settings_record record = encode(preferences);

	if (memcmp(&record, &last_saved, sizeof(record)) == 0) {
		return 0;
	}
	struct fs_file_t file;

	fs_file_t_init(&file);
	int ret = fs_open(&file, SETTINGS_TEMP, FS_O_CREATE | FS_O_WRITE | FS_O_TRUNC);

	if (ret < 0) {
		return ret;
	}
	ssize_t written = fs_write(&file, &record, sizeof(record));

	ret = fs_close(&file);
	if (written != (ssize_t)sizeof(record)) {
		return written < 0 ? written : -EIO;
	}
	if (ret < 0) {
		return ret;
	}
	/* Publish the closed file atomically so an interrupted write keeps the old settings. */
	ret = fs_rename(SETTINGS_TEMP, SETTINGS_FILE);
	if (ret == 0) {
		last_saved = record;
	}
	return ret;
}

static ssize_t read_settings(struct settings_record *record)
{
	struct fs_dirent entry;
	int ret = fs_stat(SETTINGS_FILE, &entry);

	if (ret < 0) {
		return ret;
	}
	if (entry.type != FS_DIR_ENTRY_FILE ||
	    (entry.size != sizeof(*record) && entry.size != SETTINGS_V6_SIZE &&
	     entry.size != SETTINGS_V5_SIZE &&
	     entry.size != SETTINGS_V4_SIZE &&
	     entry.size != SETTINGS_V3_SIZE &&
	     entry.size != SETTINGS_V2_SIZE &&
	     entry.size != sizeof(record->base))) {
		return -EINVAL;
	}
	struct fs_file_t file;

	fs_file_t_init(&file);
	ret = fs_open(&file, SETTINGS_FILE, FS_O_READ);
	if (ret < 0) {
		return ret;
	}
	ssize_t len = fs_read(&file, record, entry.size);

	ret = fs_close(&file);
	if (len != (ssize_t)entry.size) {
		return len < 0 ? len : -EIO;
	}
	return ret < 0 ? ret : len;
}

int app_settings_load(struct app_preferences *preferences)
{
	*preferences = defaults;
	int ret = mount_settings();

	if (ret < 0) {
		return ret;
	}
	mounted = true;
	last_saved = encode(&defaults);
	struct settings_record record = {0};
	ssize_t len = read_settings(&record);

	if (len == -ENOENT) {
		struct display_preferences legacy;

		legacy_ready = settings_subsys_init() == 0;
		if (!legacy_ready) {
			return -EIO;
		}
		len = settings_load_one(LEGACY_KEY, &legacy, sizeof(legacy));

		if (len == 0 || len == -ENOENT) {
			return 0;
		}
		if (len != (ssize_t)sizeof(legacy) || legacy.data_view > MENU_GPS_COMPASS ||
		    !display_valid(&legacy)) {
			return -EINVAL;
		}
		preferences->display = legacy;
		memset(&last_saved, 0, sizeof(last_saved));
		return app_settings_save(preferences);
	}
	if (len < 0) {
		return len;
	}
	const struct settings_record_v1 *common = &record.base;
	bool version_1 = len == sizeof(*common) &&
			 memcmp(common->version, file_version_v1, sizeof(file_version_v1)) == 0;
	bool version_2 = len == SETTINGS_V2_SIZE &&
			 memcmp(common->version, file_version_v2, sizeof(file_version_v2)) == 0;
	bool version_3 = len == SETTINGS_V3_SIZE &&
			 memcmp(common->version, file_version_v3, sizeof(file_version_v3)) == 0;
	bool version_4 = len == SETTINGS_V4_SIZE &&
			 memcmp(common->version, file_version_v4, sizeof(file_version_v4)) == 0;
	bool version_5 = len == SETTINGS_V5_SIZE &&
			 memcmp(common->version, file_version_v5, sizeof(file_version_v5)) == 0;
	bool version_6 = len == SETTINGS_V6_SIZE &&
			 memcmp(common->version, file_version_v6, sizeof(file_version_v6)) == 0;
	bool version_7 = len == SETTINGS_V7_SIZE &&
			 memcmp(common->version, file_version_v7, sizeof(file_version_v7)) == 0;
	bool version_8 = len == sizeof(record) &&
			 memcmp(common->version, file_version, sizeof(file_version)) == 0;

	if ((!version_1 && !version_2 && !version_3 && !version_4 && !version_5 && !version_6 &&
	     !version_7 && !version_8) ||
	    !display_valid(&common->display) || (record.disabled_sensors & ~BIT_MASK(APP_SENSOR_COUNT))) {
		return -EINVAL;
	}
	preferences->display = common->display;
	for (size_t axis = 0; axis < 2; axis++) {
		preferences->compass.offset[axis] = (int32_t)sys_get_le32(common->offsets[axis]);
		preferences->compass.radius[axis] = (int32_t)sys_get_le32(common->radii[axis]);
	}
	if (preferences->compass.radius[0] < 5000 || preferences->compass.radius[1] < 5000) {
		preferences->compass = defaults.compass;
	}
	if (!version_1) {
		int16_t offset = (int16_t)sys_get_le16(record.utc_offset_minutes);

		if (offset >= TIME_ZONE_MIN_MINUTES && offset <= TIME_ZONE_MAX_MINUTES &&
		    offset % TIME_ZONE_STEP_MINUTES == 0) {
			preferences->time.utc_offset_minutes = offset;
		}
		preferences->time.twelve_hour = record.twelve_hour == 1;
	}
	if (!version_1 && !version_2) {
		int16_t declination = (int16_t)sys_get_le16(record.declination_minutes);

		if (declination >= -COMPASS_DECLINATION_LIMIT_MINUTES &&
		    declination <= COMPASS_DECLINATION_LIMIT_MINUTES) {
			preferences->declination_minutes = declination;
		}
	}
	preferences->disabled_sensors = record.disabled_sensors;
	for (size_t axis = 0; axis < 3; axis++) {
		preferences->tilt_compass.offset[axis] = (int32_t)sys_get_le32(record.tilt_offsets[axis]);
		preferences->tilt_compass.radius[axis] = (int32_t)sys_get_le32(record.tilt_radii[axis]);
	}
	if (record.walking_step_cm >= WALK_STEP_MIN_CM && record.walking_step_cm <= WALK_STEP_MAX_CM) {
		preferences->walking_step_cm = record.walking_step_cm;
	}
	memcpy(preferences->fusion_units, record.fusion_units, sizeof(record.fusion_units));
	if (version_8) {
		struct altitude_calibration altitude = {
			.pressure_cpa = sys_get_le32(record.altitude_pressure_cpa),
			.reference_cpa = sys_get_le32(record.altitude_reference_cpa),
			.altitude_cm = (int32_t)sys_get_le32(record.altitude_cm),
		};

		if (altitude.pressure_cpa && altitude.reference_cpa &&
		    altitude.altitude_cm >= ALTITUDE_CAL_MIN_CM &&
		    altitude.altitude_cm <= ALTITUDE_CAL_MAX_CM) {
			preferences->altitude = altitude;
		}
	}
	last_saved = record;
	/* Keep v7 readable by older firmware until a new setting is saved. */
	return version_7 || version_8 ? 0 : app_settings_save(preferences);
}

int app_settings_reset(struct app_preferences *preferences)
{
	if (!legacy_ready) {
		int ret = settings_subsys_init();

		if (ret < 0) {
			return ret;
		}
		legacy_ready = true;
	}

	/* Remove the legacy key first so a reset cannot import it on the next boot. */
	int ret = settings_delete(LEGACY_KEY);

	if (ret < 0 && ret != -ENOENT) {
		return ret;
	}
	if (mounted) {
		ret = fs_unlink(SETTINGS_TEMP);
		if (ret < 0 && ret != -ENOENT) {
			return ret;
		}
		ret = fs_unlink(SETTINGS_FILE);
		if (ret < 0 && ret != -ENOENT) {
			return ret;
		}
	} else {
		/* A confirmed reset can also recover an unreadable settings partition. */
		ret = format_and_mount();
		if (ret < 0) {
			return ret;
		}
		mounted = true;
	}
	*preferences = defaults;
	last_saved = encode(&defaults);
	return 0;
}
