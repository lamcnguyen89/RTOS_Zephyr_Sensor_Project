# ESP32 sensor display code flow

The computer builds the firmware and uploads it over USB. The ESP32 then runs
Zephyr and draws readings from the Pimoroni Multi-Sensor Stick and Radiolink
SE100 on the Adafruit OLED Bonnet. Button B opens the menu, the joystick
highlights and selects an option, and Button A goes back or closes the menu.

```mermaid
flowchart LR
    Setup["Ubuntu setup script"] --> Workspace["Zephyr workspace, SDK, and Python tools"]
    Workspace --> Hello["Optional Hello World flash and boot check"]
    Workspace --> Build["Build the sensor display app"]
    App["C sources, project config, and board overlay"] --> Build
    Build --> Image["zephyr.bin"]
    Image --> USB["Upload over USB with west flash"]
    USB --> Boot["ESP32 boots Zephyr and runs main"]
    Boot --> Read["Read the sensor for the current page"]
    Read --> Draw["Format readings and update the OLED"]
    Draw --> Wait["Wait for the next refresh"]
    Wait --> Read
    Controls["Bonnet buttons and joystick"] --> Event["Queue a debounced press"]
    Event --> Wait
    Wait --> Navigate["Handle menu, page, or unit changes"]
    Navigate --> Read
    GPS["SE100 GPS sends NMEA over UART2"] --> Fix["Cache the latest fix and receive time"]
    Fix --> Read
```

## Set up the computer once

From the repository root, run the [installation script](../scripts/Zephyr_RTOS_Install.sh).
Use `--build-only` to prepare the computer and compile Hello World without
accessing a board. The [installation guide](Installing_Zephyr_RTOS_ESP32.md)
also covers the manual procedure and supported Ubuntu versions.

```bash
./scripts/Zephyr_RTOS_Install.sh --build-only
```

The script locates the workspace from its own file path. It checks the host,
uses `sudo` for Ubuntu packages and `dialout` group membership, then installs
the other tools in the workspace. If it adds `dialout` membership, sign out and
back in before trying to access the serial port.

| Path | Role |
| --- | --- |
| `.west/` | Marks the workspace and tells west where to find its manifest. |
| `zephyr/` | Holds the pinned Zephyr `v4.2.0` source, including the kernel, board files, drivers, and Hello World sample. |
| `modules/`, `bootloader/`, `tools/` | Hold dependencies fetched from Zephyr's manifest by `west update`. |
| `.venv/` | Provides the project's Python, `west`, `esptool`, and `pyserial`. ESP32-specific versions are listed in [requirements-esp32.txt](../requirements-esp32.txt). |
| `zephyr-sdk-0.17.2/` | Provides the Xtensa compiler, linker, and host tools. |
| `.cache/` | Holds downloads and caches. The setup script checks the SDK archives and uses `west blobs fetch hal_espressif` to fetch Espressif binary dependencies. |
| `install-logs/` | Holds setup output and, for a full installer run, flash identification and serial verification logs. |

When run without `--build-only`, the installer builds
`zephyr/samples/hello_world/` in `build/esp32-hello/`, checks that the connected
ESP32 reports 4 MiB of flash, and uploads the sample. It resets the ESP32 and
listens for both the Zephyr boot banner and `Hello World! esp32_devkitc` at
115200 baud. This verifies the host setup and USB connection. The upload
replaces whatever firmware was on the board.

For manual `west` commands in an existing workspace, **source** the installer
with `--env`. Sourcing applies the environment to the current shell. This mode
sets paths such as `ZEPHYR_BASE` and `ZEPHYR_SDK_INSTALL_DIR`, prepares cache
directories, and activates `.venv` if it exists.

```bash
source scripts/Zephyr_RTOS_Install.sh --env
west --version
```

## Build and flash the sensor application

After setup, use the [sensor flash script](../scripts/flash_sensor_display.sh)
for the normal edit, build, and upload cycle. It sets its own tool paths and
runs independently of the installer. Connect the board over USB and close any
serial monitor before flashing.

```bash
./scripts/flash_sensor_display.sh
```

1. The script selects a serial port using `--port DEVICE`, then `ESP32_PORT`,
   then automatic detection of a single matching Silicon Labs CP2102 adapter.
   It checks that the device exists and that the user can read and write it.
2. `west build` configures `app/` for `esp32_devkitc/esp32/procpu`. The last
   part selects the primary CPU. `--no-sysbuild` uses the board's simple boot
   mode and builds a standalone image. Later builds reuse the selected build
   directory and recompile affected inputs.
3. `esptool flash_id` asks the ESP32 bootloader for the flash capacity.
   The script expects 4 MiB, which matches the board target's flash layout.
4. `west flash` uses the ESP32 runner to write the image from that build
   directory. The runner uses the image address and flash settings generated
   at build time. A successful upload ends with a board reset.

The flashing script includes the USB dashboard and Wi-Fi hotspot by default.
Pass `--usb-only` for a build without the hotspot.

Use `./scripts/flash_sensor_display.sh --build-only` to compile the sensor app
with the board unplugged. This is separate from the installer's `--build-only`,
which builds Hello World. Use `./scripts/flash_sensor_display.sh --port /dev/ttyUSB0`
to specify the board explicitly, replacing `/dev/ttyUSB0` if needed.

The default build outputs are in `build/sensor-display-wifi/zephyr/`. The
`--usb-only` build uses `build/sensor-display/zephyr/`.

| Output | What it contains |
| --- | --- |
| `zephyr.bin` | The binary image uploaded to the ESP32. |
| `zephyr.elf` | The linked image with symbols useful for software debugging. |
| `zephyr.dts` | The final hardware description after applying the board overlay. |
| `.config` | The resolved kernel and driver options after applying project settings. |

The sensor flash script reports whether the upload succeeded. To check the
application afterward, open the serial console using the board's actual port.

```bash
picocom --baud 115200 --flow n /dev/ttyUSB0
```

The console shows the Zephyr boot banner and then messages from
`sensor_display`. If you open the console after boot, wait for the next log
from the active page or press EN/RESET with BOOT released to see startup again.

## How the build describes the hardware

[CMakeLists.txt](../app/CMakeLists.txt) loads Zephyr's build system and adds
`main.c`, `Pimoroni_Stick_Sensor.c`, and `se100_GPS_Compass.c` to the application. Zephyr combines
these sources with the kernel and drivers. [prj.conf](../app/prj.conf) enables
the I²C, sensor, display, character framebuffer, GNSS, and logging features.
It also allocates heap and main thread stack space, enables decimal formatting,
and selects internal RAM for this ESP32 build.

The [board overlay](../app/boards/esp32_devkitc_esp32_procpu.overlay) extends
DevKitC's devicetree, which describes how the peripherals are connected. The
base board defines I²C0 with SDA on GPIO21 and SCL on GPIO22. The overlay adds
the OLED, Stick sensors, and two possible SE100 compass chips to that bus.

| Address | Device | How the app reaches it |
| --- | --- | --- |
| `0x3C` | SSD1306 OLED | Zephyr's display driver. The `zephyr,display` chosen property points to this node. |
| `0x76` | BME280 | Zephyr's sensor driver. `main.c` uses the `weather` node label. |
| `0x23` | LTR559 | I²C register reads and writes in `Pimoroni_Stick_Sensor.c`, using the `light_sensor` node label. |
| `0x6A` | LSM6DS3TR-C | I²C register reads and writes in `Pimoroni_Stick_Sensor.c`, using the `motion_sensor` node label. |
| `0x1E` | HMC5983 | `se100_GPS_Compass.c` probes the chip and uses Zephyr's register-compatible HMC5883L sensor driver. |
| `0x0E` | IST8310 | `se100_GPS_Compass.c` probes the chip and uses Zephyr's IST8310 sensor driver. |

The overlay also enables UART2 on GPIO16 and GPIO17 and attaches Zephyr's
generic NMEA GNSS driver. UART0 continues to carry the USB serial console.

The two [local bindings](../app/dts/bindings/sensor/) describe the LTR559 and
LSM6DS3TR-C as I²C devices. `I2C_DT_SPEC_GET()` uses the generated devicetree
information to get the bus and address for each chip. `DEVICE_DT_GET()` gives
`main.c` handles for the Zephyr-managed OLED and BME280. The readiness checks
tell the app whether a handle can be used after driver initialization.

The overlay also defines a `bonnet-buttons` GPIO keys device. The two buttons
and five joystick switches have their own GPIO pins. Each uses an internal
pull-up and reads as pressed when the switch pulls its pin low. The
[app wiring table](../README.md#wiring) lists the Bonnet and ESP32 pins.

## What happens after the ESP32 resets

Zephyr starts its kernel and initializes its drivers. An early app hook keeps
the 200 ms power-up delay before the BME280 driver starts. Zephyr then calls
[`main()`](../app/src/main.c), and the app restores its display settings,
compass calibration, and clock preferences from `/prefs/settings.bin`. The
first boot starts in Environment.

1. The app waits until at least 100 ms after boot before accessing the LTR559.
   It configures that sensor and the LSM6DS3TR-C, checks the BME280, and calls
   `se100_init()` to detect and initialize the compass. The first conversions
   get another 250 ms to complete.
2. Every 500 ms, the main loop checks the GPS stream and formats the menu or
   the readings for the active page. When inversion, the active group, a page,
   or a unit changes, the app saves the preferences to LittleFS. Clock format,
   UTC offset, compass calibration, and declination update the same file. The **Reset** option
   removes it.
3. `prepare_display()` probes the OLED on I²C. It retries about once a second
   until the panel responds, then initializes the driver and allocates the
   character framebuffer with a 10×16 font. The screen fits a title and three
   rows of readings.
4. `draw_screen()` clears the buffer in RAM, draws the title and values, and
   inverts the title row so it stands out. `cfb_framebuffer_finalize()` sends
   the complete bitmap to the OLED over I²C. The app sends a checked display-on
   command after the first successful frame and after a failed update.
5. The main thread waits for a Bonnet press or the next refresh deadline.
   Waiting for the deadline keeps the reading current without advancing the page.

The code reads temperature, humidity, and pressure from one BME280 sample via
`sensor_sample_fetch()` followed by `sensor_channel_get()` for each channel.
Zephyr reports pressure in kPa. `read_weather()` converts it to pascals to
format the Environment page or pass it to `format_altitude()`. The altitude
formula uses the ratio of measured pressure to the sea-level pressure from
`prj.conf`. It estimates meters, which the app can also display in feet.
See the [altitude reference instructions](../README.md#altitude-reference)
for how to set a local reference.

[`Pimoroni_Stick_Sensor.c`](../app/src/Pimoroni_Stick_Sensor.c) configures the other two chips
and decodes their data registers. The LTR559 combines two light channel counts
to estimate lux and reports a separate raw proximity count from 0 through
2047. The LSM6DS3TR-C returns six signed counts in a single read, with gyro
X/Y/Z first and acceleration X/Y/Z second. The helper converts them to degrees
per second and g. [`Pimoroni_Stick_Sensor.h`](../app/src/Pimoroni_Stick_Sensor.h) defines the
structures and functions that pass these readings to `main.c`.

[`se100_GPS_Compass.c`](../app/src/se100_GPS_Compass.c) stores each GNSS update with its receive time.
`se100_poll_gps()` checks for fresh data and tries the next baud rate when the
stream is unavailable. The GPS pages distinguish a missing stream from a
receiver that is sending data while acquiring a fix. The same module converts
GPS latitude and longitude to MGRS for the position page. The compass pages read
the active magnetometer through Zephyr's sensor API and show the field or
an approximate heading from the horizontal components.

### How a control press reaches the screen

Zephyr's `gpio-keys` driver waits for the switch to settle and emits an input
event on each press or release. `bonnet_input_cb()` listens to the Bonnet
device and queues press events for the main thread. `navigate()` handles B to
open the menu and A to go back or close it. In the menu, Up and Down move the
highlight and Center selects. The inversion option toggles the framebuffer
setting and redraws the menu. On data screens, Left and Right change pages,
and Up and Down change units or select compass calibration. Input updates appear on
the next draw, which the main thread performs immediately after a change.

### Reading errors and serial output

The app logs readings after a page or unit change, then every four seconds. The
serial output remains available if OLED initialization fails. A sensor that
fails initialization shows `Sensor error` on its page until reboot. A failed
sample or OLED write can retry on the next relevant refresh. The app logs an
error when its code first appears or changes, so a steady failure does not fill
the terminal with repeats. The Light & prox page can also show `Lux invalid`
or `Saturated` when the chip reports unusable measurements.

To follow a reading through the code, start with `main()` and `read_page()` in
`main.c`. For light or motion, follow the call into `Pimoroni_Stick_Sensor.c` to see
which bytes come from the chip. Then return to `draw_screen()` to see how the
string for that reading reaches the OLED.
