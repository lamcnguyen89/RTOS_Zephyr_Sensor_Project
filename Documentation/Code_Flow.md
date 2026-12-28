# Midnight Sensor Display code flow

The ESP32 reads the sensors, runs the tracking tools, and owns the saved
settings. Its Zephyr application thread publishes one shared snapshot. The OLED
shows readings locally, while the USB terminal, Wi-Fi dashboard, and Android app
read the snapshot and send commands back to the ESP32. The Android app embeds
the same dashboard files used by the Wi-Fi hotspot.

```mermaid
flowchart LR
    Sensors["I²C sensors and GPS over UART2"] --> Main["ESP32 application thread"]
    Controls["Bonnet buttons and joystick"] --> Main
    Main --> OLED["OLED display"]
    Main <--> Prefs["LittleFS preferences"]
    Main --> API["Shared snapshot and JSON API"]
    API -->|Queued commands| Main
    API <--> USB["USB serial adapter"]
    API <--> WiFi["Wi-Fi HTTP adapter"]
    API <--> BLE["Bluetooth LE adapter"]
    USB <--> Terminal["sensorctl.py"]
    WiFi <--> Browser["Dashboard in browser"]
    BLE <--> Android["Dashboard in Android WebView"]
```

To follow an Android reading, start in [MainActivity.kt](../Android_App_ESP32_Sensor/app/src/main/java/com/example/esp32_sensor_android_app/MainActivity.kt),
then read [WeatherBluetooth.kt](../Android_App_ESP32_Sensor/app/src/main/java/com/example/esp32_sensor_android_app/WeatherBluetooth.kt)
alongside [sensor_ble.c](../app/src/sensor_ble.c). To follow a setting change,
start at `send()` in [dashboard.js](../app/web/dashboard.js) and end at
`apply_command()` in [main.c](../app/src/main.c).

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

The default build layers `app/wifi.conf` and [app/ble.conf](../app/ble.conf)
onto `app/prj.conf` to include USB, the Wi-Fi hotspot, and Bluetooth LE.
Pass `--usb-only` to build the USB and OLED configuration. The dashboard
HTML, JavaScript, CSS, font, and favicon are compressed and embedded in the
Wi-Fi firmware at build time.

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

The console shows the Zephyr boot banner and firmware logs. If you open it
after boot, wait for the next log or press EN/RESET with BOOT released to see
startup again. Close the console before opening the same USB port with
`sensorctl.py`.

## Build the Android app

Open [Android_App_ESP32_Sensor](../Android_App_ESP32_Sensor/) in Android
Studio. Its Gradle build packages the files in [app/web](../app/web/) as
APK assets. An edit to those files reaches the Android dashboard when you
rebuild and reinstall the APK. It reaches the ESP32-hosted dashboard when
you rebuild and flash the firmware. Follow the [phone installation guide](../Android_App_ESP32_Sensor/BUILD_ON_PHONE.md)
to run the Android app on a physical phone.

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
2. Each main-loop pass checks the GPS stream and samples the enabled sensors.
   The usual refresh interval is 500 ms. Compass calibration can use a
   shorter interval. The loop applies any waiting API command, advances
   tracking and calibration, and publishes the shared snapshot before
   acknowledging the command. It also formats the active OLED page or menu.
   Settings such as unit choices, clock format, UTC offset, and declination
   are saved in LittleFS.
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
format the Environment page and publish the shared snapshot. The altitude
formula uses the ratio of measured pressure to the sea-level pressure.
The default reference comes from `prj.conf`, and a saved calibration can
replace it. The result is in meters, which clients can also display in feet.
See the [altitude calibration instructions](../README.md#calibrate-estimated-altitude)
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

## How clients read data and change settings

[`sensor_api.h`](../app/src/sensor_api.h) defines `sensor_snapshot`. The
snapshot includes a sample timestamp, sensor status codes and readings,
GPS and compass state, tracking sessions, and preferences. In
[`sensor_api.c`](../app/src/sensor_api.c), `sensor_api_publish()` updates the
shared copy under a mutex. A reader calls `sensor_api_get_snapshot()` to take
its own copy, then releases the mutex before encoding or sending data.
`get_state` returns the whole snapshot by default or a single group such as
`gps` or `settings`. The API includes `sampled_ms` and `age_ms` so clients can
judge freshness. The `bluetooth` group queries the current transport counters.

| Transport | Firmware entry point | What the client sends and receives |
| --- | --- | --- |
| USB serial | [`sensor_usb.c`](../app/src/sensor_usb.c) | `@sensor ` followed by JSON and a newline, at 115200 baud. The UART interrupt collects bytes. The USB worker processes whole lines and serializes outgoing replies with console logs. [`sensorctl.py`](../scripts/sensorctl.py) uses the prefix and request ID to match replies. |
| Wi-Fi hotspot | [`sensor_wifi.c`](../app/src/sensor_wifi.c) | HTTP at `192.168.4.1`. The ESP32 serves the dashboard assets. `GET /api/v1` returns a snapshot and `POST /api/v1` accepts JSON requests. |
| Android over BLE | [`sensor_ble.c`](../app/src/sensor_ble.c) | The phone writes a newline-terminated JSON request in GATT fragments. The ESP32 returns JSON via notifications, preceded by a two-byte little-endian length. |

All three transports call `sensor_api_reply()`. For reads, it serializes a
snapshot. For a command such as `set_declination_minutes`, it validates the
request and queues a `sensor_command`. A command mutex gives one transport
ownership of the pending operation and its result. The application thread
applies the change, saves preferences when required, publishes the updated
snapshot, and signals the waiting transport. This is why a change made in
one client appears in the others on their next poll. The wire protocol stores
declination as signed arcminutes, while the web, Android, and USB dashboards
format it as degrees and minutes. See the [list of API operations](../README.md#protocol-version-1).

## Android connection and dashboard flow

1. [MainActivity.kt](../Android_App_ESP32_Sensor/app/src/main/java/com/example/esp32_sensor_android_app/MainActivity.kt)
   opens the dashboard immediately and starts one automatic connection attempt
   per ViewModel. It requests Android permissions and prompts to turn on
   Bluetooth when needed. If the connection ends, the **Connect** button lets
   the user retry.
2. [WeatherBluetooth.kt](../Android_App_ESP32_Sensor/app/src/main/java/com/example/esp32_sensor_android_app/WeatherBluetooth.kt)
   scans for the advertised service UUID, connects as a GATT client,
   negotiates the ATT MTU (the maximum packet size), and discovers the
   characteristics. It subscribes to the compact weather stream and uses the
   first valid packet to mark the stream ready. [WeatherReading.kt](../Android_App_ESP32_Sensor/app/src/main/java/com/example/esp32_sensor_android_app/WeatherReading.kt)
   decodes that 14-byte packet. The firmware sends it about once per second.
3. [BluetoothDashboard.kt](../Android_App_ESP32_Sensor/app/src/main/java/com/example/esp32_sensor_android_app/BluetoothDashboard.kt)
   loads the APK's dashboard files into a WebView at a local origin. It
   serves an allowlist of bundled files and gives the dashboard's main page
   a message port. The same [dashboard.js](../app/web/dashboard.js) sends
   JSON over that port on Android and uses HTTP when a browser opens the
   ESP32 hotspot.
4. On its first JSON request, the ViewModel subscribes to the reply
   characteristic. Dashboard requests and the reply subscription require an
   encrypted BLE session, so Android may prompt for pairing. The ESP32 does
   not save pairing keys. A new connection may prompt again. The ESP32
   accepts one BLE client at a time.
5. Android sends one request at a time. Each write waits for its GATT
   acknowledgment before the next fragment is sent. The firmware's BLE
   receive callback assembles the request, then wakes the BLE worker to call
   `sensor_api_reply()`. Android waits for the final write acknowledgment
   and the full reply before passing the result to JavaScript. The dashboard
   uses the next snapshot to update readings and controls.

```mermaid
sequenceDiagram
    participant Page as dashboard.js in WebView
    participant Phone as WeatherBluetooth
    participant Radio as ESP32 BLE worker
    participant API as sensor_api.c
    participant Main as ESP32 application thread
    Page->>Phone: JSON through the message port
    Phone->>Radio: Acknowledged GATT writes
    Radio->>API: Complete JSON request
    alt Read sensor state
        API->>API: Copy and encode the latest snapshot
    else Change a setting or run a tool
        API->>Main: Queue the command
        Main-->>API: Publish updated state and signal completion
    end
    API-->>Radio: JSON reply
    Radio-->>Phone: Length prefix and reply notifications
    Phone-->>Page: Complete reply through the message port
```

The ViewModel holds the BLE connection across Android Activity recreation.
It posts GATT callbacks to the main thread and checks that each callback
belongs to the current connection. The WebView owns its own message port,
which closes when the view is released. If a transfer times out, the app
closes the BLE session, reports the error, and lets the user reconnect.
The dashboard checks the sample age before showing **Live** and disables
controls when readings are stale or a command is pending.

## How a Bonnet control press reaches the OLED

Zephyr's `gpio-keys` driver waits for the switch to settle and emits an input
event on each press or release. `bonnet_input_cb()` listens to the Bonnet
device and queues press events for the main thread. `navigate()` handles B to
open the menu and A to go back or close it. In the menu, Up and Down move the
highlight and Center selects. The inversion option toggles the framebuffer
setting and redraws the menu. On data screens, Left and Right change pages,
and Up and Down change units or select compass calibration. Input updates appear on
the next draw, which the main thread performs immediately after a change.

## Debug the data path

The app logs readings after a page or unit change, then every four seconds. The
serial output remains available if OLED initialization fails. A sensor that
fails initialization shows `Sensor error` on its page until reboot. A failed
sample or OLED write can retry on the next relevant refresh. The app logs an
error when its code first appears or changes, so a steady failure does not fill
the terminal with repeats. The Light & prox page can also show `Lux invalid`
or `Saturated` when the chip reports unusable measurements.

To check what the board has published and whether BLE is active, run these
from the repository root with the USB port free:

```bash
.venv/bin/python scripts/sensorctl.py json --group environment
.venv/bin/python scripts/sensorctl.py json --group bluetooth
```

On Android, use Logcat to inspect connection and pairing events. If the USB
snapshot contains the expected reading and the Android dashboard does not,
follow the reply from `reply_to_request()` in `sensor_ble.c` to
`receiveDashboard()` in `WeatherBluetooth.kt`, then check `refresh()` in
`dashboard.js`.
