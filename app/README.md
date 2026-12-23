# ESP32 sensor display

This Zephyr 4.2 application displays measurements from the Pimoroni PIM745
Multi-Sensor Stick and the Radiolink SE100 GPS/compass on the Adafruit 128×64
OLED Bonnet. The selected page updates twice per second.

See [Code Flow](../Documentation/Code_Flow.md) for a walkthrough of the scripts,
the build, and the firmware's main loop.

## Controls and units

- **B** opens the menu. **Up / Down** highlight **Environment**,
  **GPS/Compass**, or **Invert OLED**. Press the joystick **Center** to select.
- **A** goes back from a sensor page to the menu. Press **A** again to return
  to Environment. If you opened the menu with **B**, **A** dismisses it and
  resumes the page you were viewing.
- **Invert OLED** switches the colors immediately and leaves the menu open.
  The setting applies to every screen until changed again or the ESP32 restarts.
- On a sensor screen, **Left / Right** cycle through that group's pages.
  **Up / Down** cycle through the active page's units or options. The ESP32
  remembers the last page in each group and each page's units until restart.

| Page, in Right button order | Default | Other units |
| --- | --- | --- |
| Environment | °C, hPa, % RH | °F, inHg, % RH |
| Altitude est | Feet | Meters |
| Light & prox | Lux and raw proximity (0–2047 counts) | Foot-candles and the same proximity counts |
| Accel | g | m/s² or ft/s² |
| Gyro | Degrees per second | Radians per second or revolutions per minute |

## GPS and compass pages

| Page | Default | Other units and options |
| --- | --- | --- |
| GPS Position | Latitude and longitude in decimal degrees | Degrees and decimal minutes |
| GPS Motion | Altitude in meters, ground speed in km/h | Feet and mph, or feet and knots |
| Compass | Magnetic heading in degrees | Radians, Compass Cal |
| Field | X, Y, and Z in µT | Milligauss |

GPS Position also shows fix status and satellites used. GPS Motion also
shows HDOP, which has no units.

`No GPS data` means the ESP32 hasn't decoded a recent NMEA update.
`No GPS fix` means it is receiving updates while the receiver is acquiring
satellites. For a fix, place the antenna where it has a clear view of the sky.
The heading uses the compass chip's X/Y axes. Keep the unit level for a
magnetic heading.

### Compass calibration

1. Open the **Compass** page in **GPS/Compass**. Press **Up / Down** until
   the title reads **Compass Cal**.
2. Press **Center** to start a 20-second countdown. Keep the assembled unit
   level and slowly rotate it through a full circle before time runs out.
   Press **A** to cancel.
3. **Cal applied** confirms that the firmware applied the new calibration.
   Press **Up / Down** to return to the heading. **Try again** means the samples
   did not cover enough of the turn. Canceling or retrying keeps any earlier
   calibration. Calibration lasts until restart and applies to the heading.

## Altitude reference

The altitude estimate uses the BME280's measured pressure and a reference
pressure at sea level. The default is **1013.25 hPa** (29.92 inHg), which gives
standard pressure altitude. A change in the weather can move this reading
even when the board stays still. Florida covers many elevations and pressure
conditions, so the state alone does not determine the reference. The screen
shows the reference it is using. [National Weather Service pressure definitions](https://www.weather.gov/bou/pressure_definitions)

For a closer estimate of your local elevation, find a current sea-level
pressure or nearby airport altimeter setting and set
`CONFIG_SENSOR_DISPLAY_SEA_LEVEL_PRESSURE_PA` in [prj.conf](prj.conf), then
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

The [board overlay](boards/esp32_devkitc_esp32_procpu.overlay) sets the OLED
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
| Joystick up | 11 | GPIO27 | Move menu highlight up or select next Environment unit |
| Joystick down | 15 | GPIO32 | Move menu highlight down or select previous Environment unit |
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
See the bundled [SE100 manual](../Documentation/SE100_GPS_Manual.pdf) for the
older module and [Radiolink's SE100 manual](https://www.radiolink.com/se100_manual)
for the updated model.

The app starts at 9600 baud and also checks 38400, 57600, 115200, and 19200
when it stops receiving data. The receiver must output NMEA GGA and RMC.
If the SE100 retained a UBX-only Pixhawk configuration, enable those two NMEA
messages on its UART. The firmware detects an HMC5983 at `0x1E` or an IST8310
at `0x0E` during startup. `No compass` indicates neither driver initialized.

## Build and flash

Connect the ESP32 over USB and close any serial monitor. Run the flash script
from the project root after the [Zephyr setup](../Documentation/Installing_Zephyr_RTOS_ESP32.md).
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

The OLED starts on Environment. Press B, Down, then Center to open GPS Position.
Press Right to see GPS Motion, Compass, and Field. Press A to return to the menu.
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
check that the Environment page appears on its own.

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
