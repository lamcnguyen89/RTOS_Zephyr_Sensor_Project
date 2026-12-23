# ESP32 sensor display

This Zephyr 4.2 application reads the Pimoroni PIM745 Multi-Sensor Stick and
displays its measurements on the Adafruit 128×64 OLED Bonnet. It changes pages
every four seconds and updates the active page twice per second. The Bonnet
buttons and joystick can stay disconnected.

See [Code Flow](../Documentation/Code_Flow.md) for a walkthrough of the scripts,
the build, and the firmware's main loop.

| Page | Readings |
| --- | --- |
| Environment | Temperature (°C), relative humidity (%), and pressure (hPa) |
| Light & prox | Ambient light (lux) and raw proximity (0–2047 counts) |
| Accel | X, Y, and Z acceleration (g) |
| Gyro | X, Y, and Z angular velocity (degrees per second) |

## Wiring

Both peripherals share the ESP32's 3.3 V I²C bus. The Bonnet's STEMMA QT
connector can share this bus with the Stick's Qwiic/STEMMA QT connector. Keep
the wiring on the 3.3 V rail and check the signal labels on your cable.

| ESP32 | Both peripherals |
| --- | --- |
| 3V3 | 3.3 V |
| GND | GND |
| GPIO21 | SDA |
| GPIO22 | SCL |

The [board overlay](boards/esp32_devkitc_esp32_procpu.overlay) sets the OLED
to SSD1306 at `0x3C`, the BME280 to `0x76`, the LTR559 to `0x23`, and the
LSM6DS3TR-C to `0x6A`.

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

The OLED should start on Environment and cycle through all four pages. Cover
the light sensor and tilt the Stick to see the values change. The serial
console logs each page's readings as it appears, including when the OLED
fails to initialize. If the OLED is blank or a page shows `Sensor error`,
check the console and the shared SDA, SCL, ground, and power connections.

Hardware references include the [Adafruit Bonnet guide](https://learn.adafruit.com/adafruit-128x64-oled-bonnet-for-raspberry-pi/usage)
and [Pimoroni's Stick specifications](https://shop.pimoroni.com/products/multi-sensor-stick).
The lux calculation uses the coefficients from [Pimoroni's LTR559 library](https://github.com/pimoroni/ltr559-python).
