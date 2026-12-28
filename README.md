# ESP32 sensor display

This Zephyr 4.2 application displays measurements from the Pimoroni PIM745
Multi-Sensor Stick and the Radiolink SE100 GPS/compass on the Adafruit 128×64
OLED Bonnet. The selected page updates twice per second.

See [Code Flow](Documentation/Code_Flow.md) for a walkthrough of the scripts,
the build, and the firmware's main loop.

## Setup and install

On Ubuntu, connect the ESP32 with a USB data cable and close any serial monitor.
From the project root, run these commands in order:

```bash
./scripts/Zephyr_RTOS_Install.sh
./scripts/flash_sensor_display.sh
```

The first script creates the private `app/wifi.conf`, then installs the Zephyr
tools and flashes a Hello World test. It prompts for a hotspot password when
creating the config. The second script builds and flashes the app with the USB
dashboard, standalone Wi-Fi web dashboard, and Bluetooth LE telemetry. If Zephyr is already
set up for this project, run only the second command. [Full installation guide](Documentation/Installing_Zephyr_RTOS_ESP32.md)

## USB terminal dashboard and sensor API

The USB dashboard works with the Bonnet disconnected. Build and flash the
firmware, then close any other serial monitor and run the dashboard.

```bash
./scripts/flash_sensor_display.sh
.venv/bin/python scripts/sensorctl.py
```

Use **o**, **e**, **g**, **t**, and **s** to switch between Overview,
Environment, GPS and Compass, Tracking, and Settings. The footer shows the
keys for changing units, running tracking sessions, and editing settings.
**Up/Down** scroll, and **q** closes the dashboard. Calibration and tracking
run on the ESP32 and continue when you close the terminal. GPS reception and
satellite fix are shown separately. If the port is already open in another
tool, close that tool first.

You can also read snapshots for scripts or send individual commands.

```bash
.venv/bin/python scripts/sensorctl.py json --group gps
.venv/bin/python scripts/sensorctl.py json --follow
.venv/bin/python scripts/sensorctl.py command walk_start
.venv/bin/python scripts/sensorctl.py command walk_stop
```

### Standalone Wi-Fi

Run `./scripts/flash_sensor_display.sh` to flash the USB dashboard, router-free
Wi-Fi web dashboard, and Bluetooth LE telemetry together. Use `--usb-only` for
the USB dashboard by itself.

1. Use the password you chose during installation. The installer saves it
   as `CONFIG_SENSOR_WIFI_PASSWORD` in the Git-ignored `app/wifi.conf`. With no configured password, the board generates
   one on each boot. In that case, open
   the 115200-baud serial console and press **EN** to see it in the startup log.
2. Join **Sensor-ESP32** on your phone or computer. If the device reports that
   the network has no internet, stay connected to it.
3. Open **http://sensor-esp32.local/**. If your device cannot resolve the
   local name, open **http://192.168.4.1/**.

A fresh clone includes [the Wi-Fi template](app/wifi.conf.example).
The installer creates `app/wifi.conf` from that template. Choose 8 to 63
printable ASCII characters at the hidden password prompt, or press **Enter**
for a random password at each boot. A noninteractive install creates the file
with a blank password. An existing config is preserved on a normal installer run.

If the Zephyr tools are already installed, create the file or change its
password without flashing Hello World:

```bash
./scripts/Zephyr_RTOS_Install.sh --wifi-config-only
./scripts/flash_sensor_display.sh
```

To rename the address, edit `CONFIG_NET_HOSTNAME` in your generated `app/wifi.conf`
and run the flashing script again. Use a single label of letters, numbers,
and hyphens, without `.local`. For example, `CONFIG_NET_HOSTNAME="trail-sensors"`
gives **http://trail-sensors.local/**. The Wi-Fi network name is still
**Sensor-ESP32**.

The dashboard serves all of its HTML, CSS, and JavaScript from the ESP32.
The browser refreshes readings about once a second and holds the last 60
chart samples. Use **GPS & Compass** for fix status and calibration,
**Tracking** for Trip, Walking, Elevation, and Return to Start, and
**Settings** for sensor switches and device preferences.

The JSON API is also available directly.

```bash
curl http://192.168.4.1/api/v1
curl -H 'Content-Type: application/json' \
    --data '{"v":1,"id":7,"op":"get_state","group":"gps"}' \
    http://192.168.4.1/api/v1
```

### Calibrate estimated altitude

At a known elevation, stop **Elevation** tracking, then use **Calibrate
altitude** on the web dashboard's Overview page. Enter the known elevation
in meters or feet. In the USB dashboard, open **Environment** and press
**A** to calibrate in the displayed altitude unit or **Z** to reset.

The ESP32 samples the current pressure, calculates a sea-level reference,
and saves the calibration in LittleFS. The estimate and future Elevation
sessions use the same reference. The saved altitude, measured pressure, and
reference pressure are visible to every client through the settings snapshot.
**Reset altitude reference** is also available on the web dashboard. Weather
changes can shift the estimate after calibration.

### Protocol version 1

Over USB, use 115200 baud, 8N1, and prefix each JSON request and reply with
`@sensor `. Terminate each message with a newline. Console diagnostics share
the port and do not have this prefix. Send one request at a time and match the
response's `id` to the request. Over HTTP, use plain JSON in a GET response or
a POST request and response. POST requests use `Content-Type: application/json`.
The request limit is 256 bytes, excluding serial framing.

Every request includes `v: 1`, a nonnegative integer `id`, and `op`.
Responses include the same ID and either `ok: true` or `ok: false` with an
`error` code. `get_state` accepts an optional `group` of `environment`,
`gps`, `tools`, `settings`, `bluetooth`, or `all` (default). Measurements include unit
suffixes in their field names. The snapshot's `sampled_ms` and `age_ms` use
device monotonic time. A missing field or JSON `null` means a value is
unavailable. Check sensor and fix statuses before using measurements.

| Operations | Arguments |
| --- | --- |
| `trip_start`, `trip_stop`, `mark_start`, `elevation_start`, `elevation_stop`, `walk_start`, `walk_stop` | None |
| `calibrate_altitude`, `reset_altitude_calibration` | Calibrate takes signed whole centimeters in `value`. Reset takes no argument. Stop Elevation tracking first. |
| `calibrate_level`, `calibrate_tilt`, `cancel_calibration` | None |
| `set_enabled` | `slot` 0–4 for Weather, Light, Motion, GPS, Compass. `value` 0 or 1. |
| `set_step_cm`, `set_declination_minutes`, `set_utc_offset_minutes`, `set_clock_hours` | Integer `value`. Minutes are signed; east is positive for declination. |
| `set_units` | `slot` 0–8 for Environment, Altitude, Light, Accel, Gyro, GPS Position, GPS Motion, Compass, Field. `value` is the zero-based option in the tables below, with Compass direction at index 3. |
| `set_fusion_units` | `slot` 0–4 for Trip, Tilt Compass, Return Start, Elevation, Walking. `value` is the zero-based option listed below. |
| `set_oled_inverted`, `reset_settings` | `value` 0 or 1 for inversion. Reset requires `value: 1` and clears saved preferences and calibration. |

## Bluetooth LE telemetry

The default firmware advertises as **Sensor-ESP32**. On an Android phone, open
[nRF Connect for Mobile](https://www.nordicsemi.com/Products/Development-tools/nRF-Connect-for-mobile),
scan for the ESP32, connect, and enable notifications on the weather
characteristic. The ESP32 supports one BLE client and queues a reading about
once a second while it is subscribed. The characteristic also supports a
direct read.

- Service UUID `f0909608-3c12-40af-8fda-06757647351f`
- Weather characteristic UUID `f0909609-3c12-40af-8fda-06757647351f`

The version 1 payload is 14 bytes, little-endian. An unset validity bit means
the corresponding reading is unavailable. A disconnected client should clear
its live-reading status.

| Offset | Type | Field |
| --- | --- | --- |
| 0 | uint8 | Format version (1) |
| 1 | uint8 | Flags. Bits 0, 1, and 2 mark valid temperature, humidity, and pressure. Bit 3 means weather is disabled. |
| 2 | uint32 | Sample monotonic uptime in milliseconds, wraps after about 49.7 days |
| 6 | int16 | Temperature in hundredths of a degree Celsius |
| 8 | uint16 | Relative humidity in hundredths of a percent |
| 10 | uint32 | Pressure in pascals |

Open **Settings → Bluetooth** in the web or USB dashboard to see whether the
device is advertising, connected, or streaming, along with notification counts
and recent error codes. Queued notifications count successful submissions to
the BLE stack. Use the USB console at 115200 baud for startup and connection
logs, or stream the diagnostic group as JSON.

```bash
.venv/bin/python scripts/sensorctl.py json --group bluetooth --follow
curl -H 'Content-Type: application/json' \
    --data '{"v":1,"id":1,"op":"get_state","group":"bluetooth"}' \
    http://192.168.4.1/api/v1
```

### Midnight Sensor Display Android app

Open `Android_App_ESP32_Sensor` in Android Studio and run the app on a physical
Android phone. Disconnect nRF Connect first, then open **Midnight Sensor Display**.
The app opens the full dashboard and connects automatically. Grant the
requested Bluetooth permission and accept the Android pairing prompt if it
appears. If a connection fails, tap **Connect** above the dashboard to retry.

The dashboard includes environment and motion readings, GPS and compass,
tracking, calibration, and settings. The dashboard sends the same
`/api/v1` requests and commands over an encrypted BLE connection, so settings
and tracking changes are visible from the web and USB dashboards too.

## Controls and units

- **B** opens the menu. Its first row scrolls the configured GPS time and date
  (for example, `23-Dec-2026`) on one line. Pressing **Center** on that row has no action.
  **Up / Down** highlight **Set Time**, **Environment**,
  **GPS/Compass**, **Sensor Fusion**, **Settings**, or **Reset**. Press the joystick
  **Center** to select.
- **A** goes back from a sensor page to the menu. Press **A** again to return
  to Environment. If you opened the menu with **B**, **A** dismisses it and
  resumes the page you were viewing.
- On a sensor screen, **Left / Right** cycle through that group's pages.
  **Up / Down** cycle through the active page's units or options. The ESP32
  saves the active group, each page's units, and the last page in Environment
  and GPS/Compass. Sensor Fusion opens on Trip.
- **Reset** opens a confirmation screen. Press **Center** again to
  erase the saved settings and return to Environment with the default colors
  and units. Press **A** to cancel. Reset enables every sensor and clears
  compass calibration.

| Page, in Right button order | Default | Other units |
| --- | --- | --- |
| Environment | °C, hPa, % RH | °F, inHg, % RH |
| Altitude est | Feet | Meters |
| Light & prox | Lux and raw proximity (0–2047 counts) | Foot-candles and the same proximity counts |
| Accel | g | m/s² or ft/s² |
| Gyro | Degrees per second | Radians per second or revolutions per minute |

## Settings

Press **B**, highlight **Settings**, and press **Center**. Use **Up / Down** to
highlight an option and **Center** to toggle it. Press **A** to return to the
main menu.

- **OLED Inv** switches the colors on every screen.
- **Weather** controls temperature, humidity, pressure, and estimated altitude.
  Turning it off also pauses Elevation gain and loss.
  **Light** controls ambient light and proximity. **Motion** controls the
  accelerometer and gyroscope.
- **GPS** controls GPS position, speed, time, and Trip measurements. Turning GPS
  off during a trip keeps its totals and treats the disabled period as a gap.
  Walking Distance can estimate distance with GPS off.
  **Compass** controls heading and magnetic field readings.

These toggles control which readings the firmware uses. Disabled sensor pages
show **Sensor Off**. The app saves toggles in `/prefs/settings.bin` on the
ESP32's LittleFS partition, along with the last selected view, units, compass
calibration and declination, and clock preferences. All sensors start enabled
on a fresh install or after an upgrade from firmware without sensor toggles.

## Sensor Fusion

Press **Up / Down** to cycle the units for the current tool. Each tool saves
its own selection.

| Tool | Display options |
| --- | --- |
| Trip | Meters/kilometers and km/h, or feet/miles and mph |
| Tilt Compass | Degrees, radians, or cardinal direction |
| Return Start | Meters/kilometers or feet/miles. Bearing is shown in degrees. |
| Elevation | Meters or feet |
| Walking Distance | Meters/kilometers or feet/miles |

Open **Sensor Fusion** to see **Trip**. Wait for **Center Start**, then press
the joystick **Center** to begin. The trip uses the SE100's ground speed and
requires a current GPS fix with HDOP of 5.0 or better.

- **Dist** is tracked ground distance in meters or kilometers. **Avg** is
  average speed over the whole trip, including stops. **Mov** is average
  speed while moving. Speeds below 0.5 m/s count as stopped.
- Press **Center** again to stop and keep the totals on screen. The next
  start clears the totals. Trip data is stored in RAM for the current power
  session.
- Use **Left / Right** to cycle through Trip, Tilt-compensated Compass, Return
  to Start Arrow, Elevation Gain/Loss, and Walking Distance During GPS Gaps.
  Tracking continues while you use other pages or the menu.

**Trip GPS Gap** means the GPS signal or fix quality dropped. Elapsed time
keeps counting, and distance and moving time resume once there are consecutive
usable GPS updates.

### Tilt-compensated compass

From **Sensor Fusion → Trip**, press **Right** once to open **Tilt Compass**.
Enable **Motion** and **Compass** in Settings. After calibration, the heading
fills the OLED. Press **Center** to recalibrate. The compass applies the saved
magnetic declination from **GPS/Compass → Compass → Declination**. The numeric
views show **True** when a nonzero correction is set.

1. Secure the SE100 and the motion sensor to the same assembly so they tilt
   together. The default assumes the two sensors' X, Y, and Z axes point in the
   same directions, with +X forward and +Z up when the assembly is flat. For
   other axis-aligned mountings, adjust `compass-accel-axes` in the
   [board overlay](app/boards/esp32_devkitc_esp32_procpu.overlay) and rebuild.
   Each entry selects the accelerometer axis for the corresponding SE100 X,
   Y, or Z axis. For example, `<2 (-1) 3>` maps them to +Y, −X, and +Z.
2. Press **Center** on **Tilt Compass**. Slowly turn the assembled unit through
   yaw, pitch, and roll for 30 seconds. **Cal saved** confirms that the
   three-axis calibration was stored in `/prefs/settings.bin`. **Try again**
   means the samples need more coverage. Press **A** to cancel.
3. After calibration, aim at a fixed direction and tilt the unit slowly to
   check that the heading stays close. **Hold steady** appears when the unit
   detects fast rotation or acceleration outside its gravity check. **Too
   steep** means the forward axis is nearly vertical.

The heading uses gravity from the accelerometer to remove the vertical
component of the magnetic field. [NXP tilt-compensated compass application note](https://www.nxp.com/docs/en/application-note/AN4248.pdf)

### Return to start arrow

From **Trip**, press **Right** twice to open **Return Start**. Starting a new
trip marks its first GPS position automatically. You can also press **Center**
on **Return Start** to mark your current position with a usable GPS fix,
replacing any previous mark. The point is kept for the current power session.

The screen shows straight-line distance and **Brg**, the bearing to the start
in degrees clockwise from true north. Enable **GPS**, **Motion**, and
**Compass** for the arrow, and calibrate **Tilt Compass** and set your local
declination. The top of the screen represents the unit's forward direction.
The arrow uses the compass heading, so it works while you stand still.

**Near start** appears within 10 meters, where GPS jitter can make the arrow
unstable. If the compass heading is unavailable, the GPS distance and bearing
are still shown when a usable fix is available.

### Elevation gain and loss

From **Trip**, press **Right** three times to open **Elevation**. Enable
**Weather** in Settings, then press **Center** to start measuring. The page
shows cumulative **Gain**, cumulative **Loss**, and current **Alt**.
Press **Center** again to stop and keep the totals. Starting another elevation
session clears those totals. Elevation has its own start and stop controls and
continues measuring while you use other pages. Totals are kept for the current
power session.

The BME280 tracks pressure changes. A 3-meter reversal threshold filters out
small swings. When good GPS altitude fixes are available, they provide an
absolute reference and gradually correct pressure drift. Elevation also works
with pressure alone, using the configured sea-level pressure for its altitude
estimate. If pressure readings become unavailable, the totals pause and
resume from the next usable reading, skipping the gap.

### Walking distance during GPS gaps

From **Trip**, press **Left** once to open **Walking Dist**. Enable **Motion**
in Settings. GPS is optional and may be off for the entire walk.

- Press **Center** to start. Press it again to stop and keep the totals. A new
  walk clears the totals. The tracker runs while you use other pages.
- **Walk GPS** uses ground speed between usable GPS fixes. **Walk Steps** uses
  the motion sensor's step count and your step length during GPS gaps or while
  GPS is disabled. The distance total includes both sources, and **Est** shows
  the step-based portion while tracking. GPS recovery starts a new measured
  interval at the first good fix.
- The default step length is **70 cm per step**. To calibrate, measure the
  distance you cover over 20 or more normal steps and divide by the step
  count. With walking stopped, open **Settings → Walk Step** and use **Up / Down**
  to adjust in 1 cm increments. Press **Center** or **A** to go back. The app
  saves the step length in `/prefs/settings.bin`.

Carry the sensor close to your body and use a continuous walking pace. The
pedometer looks for consecutive steps, so very short bouts can be missed.
[LSM6DS3TR-C pedometer application note](https://www.st.com.cn/resource/en/application_note/an5130-lsm6ds3trc-alwayson-3d-accelerometer-and-3d-gyroscope-stmicroelectronics.pdf)

## GPS and compass pages

| Page | Default | Other units and options |
| --- | --- | --- |
| GPS Position | Latitude and longitude in decimal degrees | Degrees and decimal minutes, MGRS |
| GPS Motion | Altitude in meters, ground speed in km/h | Feet and mph, or feet and knots |
| Compass | Heading in degrees | Radians, Compass Cal, direction (N, NE, E, SE, S, SW, W, NW), and Declination |
| Field | X, Y, and Z in µT | Milligauss |

The latitude and longitude views also show fix status and satellites used.
From decimal degrees, press **Down** once to open **GPS MGRS**. Read the grid
zone and square on the first line, then the six easting digits (`E`) and
six northing digits (`N`). The polar grid uses a letter in place of the
numbered zone. The sixth digit in each group gives a tenth of a meter in the
extended grid format. Keep the first five digits in each group for standard
one-meter MGRS. Actual position accuracy depends on the GPS fix. GPS Motion
also shows HDOP, which has no units.

`No GPS data` means the ESP32 hasn't decoded a recent NMEA update.
`No GPS fix` means it is receiving updates while the receiver is acquiring
satellites. For a fix, place the antenna where it has a clear view of the sky.
The heading uses the compass chip's X/Y axes. Keep the unit level for a
heading. From the degrees view, press **Down** twice for the eight-point
direction view. It shows the direction in large, centered letters. A compass
heading shows **Uncalibrated** until a calibration is applied.

### Magnetic declination

1. On **Compass**, cycle **Up / Down** to **Declination**. From the degrees view,
   **Down** once opens it. Press **Center** to edit.
2. Press **Left** for west (negative) or **Right** for east (positive).
   Use **Up / Down** to adjust degrees, then press **Center** to switch to minutes.
3. Use **Up / Down** to adjust minutes. Press **Center** to save or **A** to cancel.

The app adds the saved declination to the magnetic heading in all heading
views. A nonzero value gives a true-north heading (`True` in degrees or `T` in
radians). Use `0°00′` for magnetic north. [NOAA magnetic declination guide](https://www.ncei.noaa.gov/products/magnetic-declination)

### Compass calibration

1. Open the **Compass** page in **GPS/Compass**. Press **Up / Down** until
   the title reads **Compass Cal**.
2. Press **Center** to start a 20-second countdown. Keep the assembled unit
   level and slowly rotate it through a full circle before time runs out.
   Press **A** to cancel.
3. **Cal saved** confirms that the app applied and stored the new calibration.
   Press **Up / Down** to return to the heading. **Try again** means the samples
   did not cover enough of the turn. Canceling or retrying keeps any earlier
   calibration. **Cal RAM only** means the new calibration could only be applied
   for the current session. A saved calibration applies to the heading after restart.

## GPS Time

Open **Set Time** from the main menu to see the GPS time and date (`YYYY-MM-DD`).
The clock waits for a GPS fix and defaults to UTC in 24-hour format.

- Press **Up / Down** to toggle between 12-hour and 24-hour time.
- Press **Left / Right** to open **Timezone**. The screen previews local time as
  you adjust the UTC offset. Use **Up / Down** to change it by 15 minutes, or
  **Left / Right** to change it by one hour.
  Press **Center** or **A** to return to the clock.
- The UTC offset is fixed. If your local time changes for daylight saving,
  adjust the offset on the **Timezone** screen.

## Altitude reference

The altitude estimate uses the BME280's measured pressure and a reference
pressure at sea level. The default is **1013.25 hPa** (29.92 inHg), which gives
standard pressure altitude. A change in the weather can move this reading
even when the board stays still. Florida covers many elevations and pressure
conditions, so the state alone does not determine the reference. The screen
shows the reference it is using. [National Weather Service pressure definitions](https://www.weather.gov/bou/pressure_definitions)

For a closer estimate of your local elevation, find a current sea-level
pressure or nearby airport altimeter setting and set
`CONFIG_SENSOR_DISPLAY_SEA_LEVEL_PRESSURE_PA` in [prj.conf](app/prj.conf), then
rebuild and flash. Use pascals. For example, `1018.2 hPa` is `101820 Pa` and
`30.05 inHg` is about `101761 Pa`. Use a sea-level pressure value rather than
the station's unadjusted pressure. Update the reference as conditions change.

## Wiring

The Bonnet and Stick share the ESP32's 3.3 V I²C bus. The Bonnet's STEMMA QT
connector can share this bus with the Stick's Qwiic/STEMMA QT connector. Keep
their power wiring on the 3.3 V rail and check the signal labels on your cable.

| ESP32 | Both peripherals |
| --- | --- |
| 3V3 | 3.3 V |
| GND | GND |
| GPIO21 | SDA |
| GPIO22 | SCL |

The [board overlay](app/boards/esp32_devkitc_esp32_procpu.overlay) sets the OLED
to SSD1306 at `0x3C`, the BME280 to `0x76`, the LTR559 to `0x23`, and the
LSM6DS3TR-C to `0x6A`.

The Bonnet control wires use these assignments from the project wiring notes.
The physical pin numbers refer to the Bonnet's Raspberry Pi header. Each
control grounds its input when pressed. Zephyr enables the ESP32 pull-ups and
debounces the switches for 30 ms. The controls share the same ground as the OLED.

| Control | Bonnet physical pin | ESP32 pin | Action |
| --- | --- | --- | --- |
| Button A | 29 | GPIO25 | Go back or close the menu |
| Button B | 31 | GPIO26 | Open the menu |
| Joystick up | 11 | GPIO27 | Move menu highlight up or cycle forward through units |
| Joystick down | 15 | GPIO32 | Move menu highlight down or cycle backward through units |
| Joystick left | 13 | GPIO33 | Previous sensor page |
| Joystick right | 16 | GPIO18 | Next sensor page |
| Joystick center press | 7 | GPIO19 | Select highlighted menu option |

If you used different ESP32 pins, change the `gpios` entries in the board overlay
before flashing. [Adafruit Bonnet control guide](https://learn.adafruit.com/adafruit-128x64-oled-bonnet-for-raspberry-pi/usage)

### SE100

The SE100 uses UART2 for GPS and the shared I²C bus for the compass. Connect
each device’s UART transmit pin to the other device’s receive pin. Wire colors
refer to the original SE100 cable. Verify the signals if you use an adapter.

| SE100 signal | Original wire | ESP32 connection |
| --- | --- | --- |
| VCC | Red | 5 V supply |
| GND | Black | Common GND |
| GPS TX (transmit) | Orange | **GPIO16 / RX2** (receive) |
| GPS RX (receive) | White | **GPIO17 / TX2** (transmit), optional for this app |
| Compass SDA | Yellow | GPIO21 (shared SDA) |
| Compass SCL | Green | GPIO22 (shared SCL) |

For GPS reception, connect the SE100's orange TX lead to the ESP32 pin marked
`RX2` or `GPIO16`. The white RX lead can stay disconnected. If the SE100 LEDs
indicate satellite reception and the screen still says `No GPS data`, check
the orange lead and common ground first.

Use 3.3 V signal levels on the ESP32's UART and I²C pins. Keep I²C pull-ups
at 3.3 V and use level shifting if your wiring pulls the signals to 5 V.
See the bundled [SE100 manual](Documentation/SE100_GPS_Manual.pdf) for the
older module and [Radiolink's SE100 manual](https://www.radiolink.com/se100_manual)
for the updated model.

The app starts at 9600 baud and also checks 38400, 57600, 115200, and 19200
when it stops receiving data. The receiver must output NMEA GGA and RMC.
If the SE100 retained a UBX-only Pixhawk configuration, enable those two NMEA
messages on its UART. The firmware detects an HMC5983 at `0x1E` or an IST8310
at `0x0E` during startup. `No compass` indicates neither driver initialized.

## Build and flash

Connect the ESP32 over USB and close any serial monitor. Run the flash script
from the project root after the [Zephyr setup](Documentation/Installing_Zephyr_RTOS_ESP32.md).
It builds the app and replaces the current firmware.

```bash
./scripts/flash_sensor_display.sh
```

If automatic port detection can't select your board, pass its serial device
with `--port` or set `ESP32_PORT`. To compile without flashing, pass
`--build-only`.

```bash
./scripts/flash_sensor_display.sh --port /dev/ttyUSB0
picocom --baud 115200 --flow n /dev/ttyUSB0
```

The OLED starts on Environment the first time. Press B and select GPS/Compass
to open that group, then use Right to cycle through its pages. Press A to return
to the menu.
The serial console reports compass detection, the GPS baud rate once data
arrives, and readings from the displayed page. If the OLED is blank or a page
shows `Sensor error`, check the console and the shared SDA, SCL, ground, and
power connections.

### Cold start over USB

After flashing, close the serial monitor, unplug the ESP32's USB cable, and
reconnect it without pressing EN or BOOT. The firmware gives the OLED at least
200 ms to settle and checks for an I²C response before initializing it. If the
OLED is slow to respond, the app checks again about once a second while
continuing to report sensor readings. Repeat the cold start several times to
check that the saved page appears with the units and colors you selected.

If the display stays blank, check the 115200 baud serial console. `OLED at
0x3c did not respond` points to the panel's power or I²C connection. `OLED
update failed` means a frame write or display-on command failed and will be
retried. `OLED frame sent and display enabled` confirms both transfers.

If the ESP32 appears to have stopped booting over the computer's USB port,
repeat the test with a USB wall adapter and the computer disconnected. The
computer's USB serial control lines can affect the ESP32's reset and boot
mode. [Espressif USB serial and reset documentation](https://docs.espressif.com/projects/esptool/en/latest/esp32/advanced-topics/boot-mode-selection.html)

Hardware references include the [Adafruit Bonnet guide](https://learn.adafruit.com/adafruit-128x64-oled-bonnet-for-raspberry-pi/usage)
and [Pimoroni's Stick specifications](https://shop.pimoroni.com/products/multi-sensor-stick).
The lux calculation uses the coefficients from [Pimoroni's LTR559 library](https://github.com/pimoroni/ltr559-python).
