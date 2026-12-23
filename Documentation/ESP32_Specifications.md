# ESP32 Development Board

![Intro Image](ESP32_Images/Intro_Image.png)

## Description

This Inland ESP32 core board is a mini development board based on the ESP-WROOM-32 module. Most I/O ports are exposed through 2.54 mm pitch pin headers on both sides of the board, making it easy to connect peripherals during development and debugging.

The ESP-WROOM-32 module integrates Wi-Fi and Bluetooth with fewer than 10 external components. It includes an antenna switch, RF balun, power amplifiers, low-noise amplifiers, filters, and power-management modules. It uses TSMC's low-power 40 nm technology for power and RF performance across a variety of applications.

## Technical Specifications add explanatory comments while keeping the code executable. I’ll also write Documentation/Code_Flow.md to connect the setup, build, and flash scripts with what the ESP32 does after boo

| Specification          | Details                                    |
| ---------------------- | ------------------------------------------ |
| Microcontroller        | ESP-WROOM-32 module                        |
| USB-to-serial chip     | CP2102-GMR                                 |
| Operating voltage      | 5 V DC                                     |
| Operating current      | 80 mA average                              |
| Minimum supply current | 500 mA                                     |
| Operating temperature  | −40 °C to +85 °C                           |
| Wi-Fi modes            | Station / SoftAP / SoftAP + Station / P2P  |
| Wi-Fi protocols        | 802.11 b/g/n/e/i (802.11n: up to 150 Mbps) |
| Wi-Fi frequency range  | 2.4–2.5 GHz                                |
| Bluetooth protocols    | Bluetooth v4.2 BR/EDR and BLE              |
| Dimensions             | 55 × 26 × 13 mm                            |
| Weight                 | 9.3 g                                      |

## Board Components and Interfaces

The diagram below identifies the board's pins and interfaces.

![ESP32 Pinout](ESP32_Images/ESP32_Pinout.png)

## Specialized Pin Functions

![Pin Explanations](ESP32_Images/pin_explanations.png)

![Pin Explanations 02](ESP32_Images/pin_explanations_02.png)
