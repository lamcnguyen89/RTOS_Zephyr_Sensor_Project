# Adafruit 128 × 64 OLED Bonnet

Technical summary extracted from [Pinout.xyz — OLED Bonnet](https://pinout.xyz/pinout/oled_bonnet), accessed December 22, 2026. The tables below summarize the page rather than reproduce its full contents.

![Adafruit OLED Bonnet with display, joystick, and push buttons](OLED_Bonnet_Images/OLED_Bonnet.png)

*Board image from [Pinout.xyz](https://pinout.xyz/resources/boards/adafruit-oled-bonnet.png).*

## Technical Specifications

| Specification | Details |
| --- | --- |
| Manufacturer | Adafruit |
| Intended platform | Raspberry Pi |
| Form factor | pHAT |
| Display | 1.3-inch monochrome OLED |
| Resolution | 128 × 64 pixels |
| Pixel color | White |
| Backlight | Not required; pixels emit light |
| Controller | SSD1306 |
| Interface | I²C |
| I²C address | `0x3C` |
| Controls | Five-way joystick and two push buttons |
| GPIO usage | Nine: two I²C signals and seven control inputs |
| Power listed by source | 5 V and 3.3 V; see verification note below |

## Header Orientation

![Raspberry Pi orientation reference](OLED_Bonnet_Images/Pi_Orientation.svg)

*Orientation image from [Pinout.xyz](https://pinout.xyz/resources/pi-orientation.svg). This is a Raspberry Pi reference, not an ESP32 wiring diagram.*

## Signal Pin Assignments

![OLED Bonnet pinout guide](OLED_Bonnet_Images/Pinout_Image.png)

Physical pin numbers identify positions on the Raspberry Pi header. BCM GPIO numbers identify Raspberry Pi signals; they are **not ESP32 GPIO assignments**.

| Function | Raspberry Pi BCM GPIO | Physical header pin |
| --- | --- | --- |
| I²C SDA | GPIO2 | 3 |
| I²C SCL | GPIO3 | 5 |
| Joystick center | GPIO4 | 7 |
| Joystick up | GPIO17 | 11 |
| Joystick left | GPIO27 | 13 |
| Joystick down | GPIO22 | 15 |
| Joystick right | GPIO23 | 16 |
| Button A | GPIO5 | 29 |
| Button B | GPIO6 | 31 |

## Project Integration Notes

**Power requires verification:** The source's statement that both voltage rails are needed differs from the 3.3 V-only wiring in this project's earlier setup notes. This document records that discrepancy without resolving it. Check the actual board revision and [Adafruit's schematic](https://learn.adafruit.com/adafruit-128x64-oled-bonnet-for-raspberry-pi/downloads) before connecting power. Do not treat the source's generic 40-pin header diagram as a list of connections required by the Bonnet.

For the ESP32 implementation, assign available GPIOs in the Zephyr devicetree overlay and verify the display driver and button configuration against the selected Zephyr release. This extraction does not validate an ESP32 wiring layout or firmware configuration.

The page's Raspberry Pi Python installation commands are omitted because this project uses Zephyr. They are not Zephyr setup instructions.

## References

- [Pinout.xyz: OLED Bonnet — extraction source](https://pinout.xyz/pinout/oled_bonnet)
- [Adafruit: OLED Bonnet guide](https://learn.adafruit.com/adafruit-128x64-oled-bonnet-for-raspberry-pi)
- [Adafruit: schematic and design files](https://learn.adafruit.com/adafruit-128x64-oled-bonnet-for-raspberry-pi/downloads)
