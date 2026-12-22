# ESP32 Sensor Project — Hardware List

Bill of materials for an ESP32 sensor station running **Zephyr RTOS**, with environmental, light, and motion sensing and an OLED display with button controls.

Quantities are for one prototype. The original five items are retained below; quantities of one are assumed where the original list did not specify a count. Additional items are recommendations, not confirmed inventory. Start with USB power and add battery operation after the sensors and display work.

## Original parts

| Qty. | Part | Purpose | Specifications and notes |
| --- | --- | --- | --- |
| 1 | **Inland ESP32 Development Board, USB Type-C** | Runs Zephyr and controls the peripherals. | Confirm the module marking, board revision, and pinout. The supplied [Inland documentation](https://community.microcenter.com/kb/articles/652-inland-esp32-core-board-black-and-eco-friendly) describes an ESP-WROOM-32 board; verify that it matches your USB-C version. |
| 1 | **[Pimoroni PIM745 Multi-Sensor Stick](https://shop.pimoroni.com/en-us/products/multi-sensor-stick?variant=42169525633107)** | Measures temperature, humidity, pressure, light, proximity, acceleration, and rotation. | BME280 + LTR559 + LSM6DS3TR-C; I²C interface; 3.3 V compatible; Qw/ST connectors. The connection cable is sold separately. |
| 1 | **[Adafruit 128 × 64 OLED Bonnet, product 3531](https://www.adafruit.com/product/3531)** | Displays readings and provides user controls. | SSD1306 display, five-way joystick, and two push buttons. Its Raspberry Pi header requires jumper wiring or an adapter to connect to the ESP32. |
| 2 | **Li-ion batteries, 3.7 V nominal, 3000 mAh each** | Optional portable power. | Cell model, physical size, connector, discharge rating, and protection status are unspecified. Do not assume these are 18650 cells. See the battery section before selecting a holder or charger. |
| 1 | **Elegoo 400-point solderless breadboard** | Holds prototype wiring and distributes power and I²C signals. | Check that the ESP32 leaves accessible connection points; a wide board may need an adapter or a second breadboard. |

## Additions for the USB-powered prototype

| Qty. | Part | Need | Selection notes |
| --- | --- | --- | --- |
| 1 | **USB data cable with a USB-C device end** | Required | Match the other end to your computer. Must support data for flashing and serial logging; a charge-only cable will not work. |
| 1 | **4-pin JST-SH, 1.0 mm pitch, to male jumper cable** | Required for the sensor stick | Qwiic / STEMMA QT / Qw/ST compatible. A suitable example is the [Adafruit 4209 cable](https://www.adafruit.com/product/4209). Its male ends plug into the breadboard. |
| 1 kit | **2.54 mm jumper wires** | Required | Include at least 20 male-to-male and 20 male-to-female leads. Male-to-male leads connect the breadboard to the Bonnet's female header; male-to-female leads can connect exposed ESP32 pins to the breadboard. Allow 11 Bonnet connections when using all seven controls. |
| 1 | **Regulated 5 V USB supply, at least 1 A** | For operation away from the computer | Powers the ESP32 through its USB connector. This rating is a starting allowance, not a measured project load. A suitable computer USB port can supply the initial prototype. |
| 1 | **ESP32 breadboard adapter or additional breadboard** | If needed for physical fit | Match the exact ESP32 header spacing and pin count. A longer breadboard alone does not resolve a board that blocks all usable holes across its width. |

The sensor stick and OLED can share SDA, SCL, and ground. Using all Bonnet controls requires **nine ESP32 GPIOs total**: two for I²C and seven for buttons/joystick inputs. The Bonnet already includes these controls; separate switches are unnecessary. See the [Adafruit Bonnet guide](https://learn.adafruit.com/adafruit-128x64-oled-bonnet-for-raspberry-pi?view=all) for its connector and control details.

## Additional parts for battery operation

For an initial portable version, this list assumes **one cell in use and the second kept as a spare**. A design that uses both cells together needs a separately selected battery pack, charger, and protection arrangement. Do not connect the two loose cells in series or parallel using this single-cell parts list. See [Adafruit's multi-cell battery guidance](https://learn.adafruit.com/li-ion-and-lipoly-batteries/multi-battery-packs).

| Qty. | Part or function | Selection notes |
| --- | --- | --- |
| 1 | **Single-cell holder or matching battery connector** | Select after identifying the cell dimensions and terminals. Check connector polarity against the charger; connector shape alone does not establish polarity. |
| 1 | **Single-cell (1S) Li-ion charger with power-path/load-sharing support** | Match the cell's specified charging voltage and current. Power-path support allows the project to run while charging. A basic charging board does not necessarily provide this feature. |
| 1, if not already included | **Single-cell protection circuit** | Must provide overcharge, overdischarge, and overcurrent/short-circuit protection. It may be part of the cell or power module; verify the specifications. A charger alone is not equivalent to complete battery protection. |
| 1, if not already included | **Regulated 5 V boost converter with USB output** | Target at least 1 A output capability across the intended battery voltage range, then verify actual peak load. The cell and protection circuit must support the converter's input current. Use the regulated USB output to power the ESP32's USB connector. |
| 1 | **Power switch and insulated power leads** | Use a switch compatible with the module's enable input, or one rated for the current it interrupts. Include connectors and heat-shrink tubing for the finished assembly. |
| 1, if required | **Charger input cable and suitable USB supply** | Match the selected charger's connector and input-current requirement, including the running project load when charging simultaneously. The existing USB supply may be reusable. |

One power-management module can combine several functions above; verify which are included before buying separate boards. The [PowerBoost 1000C guide](https://learn.adafruit.com/adafruit-powerboost-1000c-load-share-usb-charge-boost/overview) illustrates combined charging, load sharing, and voltage boosting, but is not a confirmed match for the unspecified batteries.

**Do not connect a raw Li-ion cell to the ESP32's 3V3 pin.** A typical 3.7 V cell reaches 4.2 V when fully charged. Confirm the cell's limits and protection using its datasheet and the [battery voltage](https://learn.adafruit.com/li-ion-and-lipoly-batteries/voltages) and [protection guidance](https://learn.adafruit.com/li-ion-and-lipoly-batteries/protection-circuitry).

## Useful tools and optional finishing parts

| Qty. | Item | When it helps |
| --- | --- | --- |
| 1 | **Digital multimeter** | Strongly recommended for checking polarity, supply voltage, continuity, and shorts before powering the circuit. |
| 1 | **Logic analyzer compatible with 3.3 V signals** | Optional for diagnosing I²C traffic and timing problems. |
| 1 set | **2.54 mm headers, soldering iron, solder, and flux** | Needed only if a selected adapter or power module arrives without fitted headers, or when building the permanent assembly. |
| 1 | **Perfboard or prototyping PCB** | Replaces the breadboard once the design is stable. |
| 1 set | **Enclosure, standoffs, screws, and cable strain relief** | Protects and secures the finished project. Leave airflow around the environmental sensor, an opening for the light/proximity sensor, and access to the display and controls. Keep the sensor away from ESP32 and regulator heat. |
| 2, only if needed | **4.7 kΩ I²C pull-up resistors** | A typical starting value for a short, slow bus. Check existing board pull-ups first; extra parallel resistors may make the pull-up too strong. Pull SDA and SCL up to 3.3 V. |

## ESP32 and Zephyr compatibility notes

- **Board selection:** If the Inland board uses a classic ESP-WROOM-32 module, the [Zephyr ESP32-DevKitC documentation](https://docs.zephyrproject.org/latest/boards/espressif/esp32_devkitc/doc/index.html) is a useful starting point. Confirm the actual board's flash size and pin assignments before selecting the build target and writing the devicetree overlay.
- **Power and logic:** Use 3.3 V peripheral power and I²C logic for this build. The regulated 5 V source is for the ESP32 development board's USB input. Check the board regulator's available current before powering all peripherals from its 3V3 output.
- **Drivers:** Zephyr provides a [BME280 driver and binding](https://docs.zephyrproject.org/latest/build/dts/api/bindings/sensor/bosch,bme280-i2c.html). Verify SSD1306, LTR559, and LSM6DS3TR-C driver/configuration support against the Zephyr release used by the project; allow for sensor-driver integration work. Electrical compatibility alone does not establish software support.
- **I²C addresses:** Pimoroni specifies BME280 at `0x76`, LTR559 at `0x23`, and LSM6DS3TR-C at `0x6A`; Adafruit documents the Bonnet at `0x3C`. These addresses do not conflict, so an I²C multiplexer is unnecessary for this set. Confirm detection on the assembled bus. Sources: [Pimoroni specifications](https://shop.pimoroni.com/products/multi-sensor-stick), [Adafruit usage guide](https://learn.adafruit.com/adafruit-128x64-oled-bonnet-for-raspberry-pi?view=all).

**First-build additions:** USB data cable, JST-SH-to-male cable, and jumper wires, plus a multimeter if one is not already available. Add a standalone USB supply and breadboard adapter only as needed. Finalize the battery parts after identifying the exact cells.
