# Project Starting Setup

## I need to build a sensor project using RTOS Zephyr and 3 pieces of equipment: the Pimoroni Multisensor stick, the ESP32 and the Adafruit OLED Bonnet 128x64 pixels. What language to do I use, which gitignore should I use for the github repo and how to wire this?

Your three pieces of equipment can work together using **Zephyr RTOS, the C programming language, and the I²C communication protocol**. You can build a compact environmental and motion monitoring station that displays live sensor readings.

## **1. Understanding your hardware**

[Multi-Sensor Stick (BME280 + LTR559 + LSM6DS3) - The Pi Hut](https://images.openai.com/static-rsc-4/Daj59qUYSIX-g3kcGSAQV2wpxq_m8Lrf7va2qWcn2AagnTqXwNEw7kYog4VIJvf3uZoM0yzqe0n_tNnfwh0HGX7P6xvJIMutVG29MWa3c_Jaj_nOqSGOgNLkSI40r0ea5mfykaOtHqXjugX3fJ61Y4jSJjMWnGV6eV3ArxYB3wQ?purpose=inline)

**Pimoroni Multi-Sensor Stick**

Measures temperature, humidity, atmospheric pressure, light, proximity, acceleration and rotation.

[ESPRESSIF ESP32-DEVKITC V4 GETTING STARTED MANUAL Pdf Download | ManualsLib](https://images.openai.com/static-rsc-4/aNzAIfkqcKCLueuLnrHnKGvIKjkan7IMmT96Z25d5EUHFFD3VYoi-ZoIUv81WBeVXe5phLgRrFdh1OG4NgaxvaeRE8tZg-gnpKHvKuWQ-NZVh0bvyfU4Mi1cVNLeWmCmlz0VBnx5PwcASPV-9wVKgxyVI-clWQWmQq8v-XtWGKQ?purpose=inline)

**ESP32**

Runs Zephyr RTOS, collects sensor measurements, processes data and controls the display.

[Adafruit 128x64 OLED Bonnet for Raspberry Pi](https://images.openai.com/static-rsc-4/scJBgIvp64bOAJY_EGqUtAShQTYvQp6PfvL78VVWwA3GzN6E4Z36YJPKxTdQKKsrA2TOZ7k3B0GcGAGh5Ko51m_2uLKGT4EBhLz_2bzsZbh93lr6un3FGYlHBRh-gMtqELSxWVf5QUqFgk6MfvCj3LSvl4xDp7k5WFvXBIXgdMg?purpose=inline)

**Adafruit OLED Bonnet (128 × 64)**

Displays sensor readings using an SSD1306 display controller. It also includes buttons and a joystick.

## **2. What programming language should you use?**

**Use C.** It is the standard choice for developing embedded applications with Zephyr RTOS.

Your project will involve several types of files:

| Language or format      | Purpose                                                |
| ----------------------- | ------------------------------------------------------ |
| C (`.c`)                | Application logic, sensor readings and display updates |
| C headers (`.h`)        | Function declarations and data structures              |
| Devicetree (`.overlay`) | Hardware configuration and pin assignments             |
| Kconfig (`.conf`)       | Enabling Zephyr drivers and features                   |
| CMake                   | Configuring the build process                          |
| YAML                    | Dependency management, if using a West manifest        |

You can also use C++, but I recommend C for your first Zephyr project. You do not need Arduino or MicroPython for this implementation.

## **3. Which&#x20;**`.gitignore`**&#x20;should you use?**

When creating your GitHub repository, select **C** from the `.gitignore` template dropdown.

Then customize your `.gitignore` for Zephyr and CMake:

```
# Zephyr build outputs
/build/
/build-*/
/twister-out/

# Compiled files
*.o
*.a
*.elf
*.bin
*.hex
*.map

# CMake generated files
CMakeFiles/
CMakeCache.txt
cmake_install.cmake
compile_commands.json

# West local workspace metadata
.west/

# Python virtual environments
.venv/
venv/
__pycache__/

# IDE settings
.vscode/
.idea/

# Operating system files
.DS_Store
Thumbs.db
```

Do commit your C source files, `CMakeLists.txt`, `prj.conf`, Devicetree overlays and `west.yml` if you use one.

## **4. How to wire the equipment**

Both the Multi-Sensor Stick and OLED Bonnet support I²C, which means they can share the same two communication pins on the ESP32.

I am assuming you're using a standard **ESP32-WROOM-32 development board**. Zephyr's ESP32 DevKitC configuration uses GPIO21 for SDA and GPIO22 for SCL.&#x20;

[image](https://www.google.com/s2/favicons?domain=https://github.com\&sz=32)

GitHub



### **Wiring diagram**

3.3V

Ground

SDA

SCL

Logical wiring diagram — not a physical board layout. Matching colored wires represent shared electrical connections.

### **Exact wiring connections**

| ESP32  | Pimoroni sensor stick | OLED Bonnet physical pin |
| ------ | --------------------- | ------------------------ |
| 3.3V   | 3.3V                  | Pin 1                    |
| GND    | GND                   | Pin 6                    |
| GPIO21 | SDA                   | Pin 3                    |
| GPIO22 | SCL                   | Pin 5                    |

For the GPS and compass added to this project, see the [SE100 wiring table](../app/README.md#se100).

The OLED Bonnet uses the Raspberry Pi's header layout, so its physical pin numbers differ from the ESP32's GPIO numbers.&#x20;

[image](https://www.google.com/s2/favicons?domain=https://pip-assets.raspberrypi.com\&sz=32)

pip-assets.raspberrypi.com+1



### **OLED Bonnet header**

First eight header pins. Locate physical pin 1 on your actual Bonnet before connecting power.

**Important wiring precautions:**

- Disconnect USB power before wiring.
- Use **3.3V**, not 5V, for this circuit.
- Connect all grounds together.
- Leave the remaining Bonnet pins disconnected unless you want to use the buttons or joystick.
- Start with an I²C clock frequency of 100 kHz.
- Check the onboard I²C pull-up resistors before adding external ones.

### **Additional accessories you will need**

[4 Pin JST-SH Cable (Qwiic, STEMMA QT, Qw/ST)](https://images.openai.com/static-rsc-4/2NeO6oHm24CqVZdfK-FBWFPJmiPbaDirXBXQ3c_t5HL8TokSFwJf_ylgRWhNbSswxISpWK4poW7xOeXh2pzty7G4Rkc8XCvss--3QRMXAp3-p0pbSI2I1kUYjCDbI9QIUnhm_6lxDF_QK0F0kIHcRvc4zqCFSiF3gtJQwsxKD_E?purpose=inline)

**Qwiic/STEMMA QT to jumper wire cable**

For connecting the Pimoroni sensor stick.

[Placa board de 420 puntos para prototipos y prácticas de electrónica](https://images.openai.com/static-rsc-4/Aizf1KbdsU0VSBlRGaNhv3j7PeXlN-3MeKwzMikqMdpB46GWO9GylhCfd-aBwZGoIA-F5PBJmtPNa9hr-X2jbjpQbzATOVpQ-4Mdv3P1pzvsACbPJhJQifob9FNloexFrpOCDFs9T6OVAK5hw3UxxBsDu8v3Fvsn8UI8cxOqsIY?purpose=inline)

**Breadboard**

For sharing the power, ground, SDA and SCL connections.

[40 Pin Dupont Cables M-F, M-M, F-F Jumper Breadboard Wire GPIO Ribbon Pi Arduino | eBay](https://images.openai.com/static-rsc-4/M5u_BMjDwrHzZXQM5R40dPTMHy1aqTwuC0eXUPAVxUF9O56ZAWGzVelpVQ9EkQxY8p6Zum8tDJmKiPWSg-AnksHQEd5veh-UGlLcMzQgpK_JdpLXhqVY52j1H659VHw6HN5_HWK3MtpCtv6tOvCUntyxHE57xaQkY6XO_3njBEQ?purpose=inline)

**Jumper wires**

For connecting the ESP32 and the OLED Bonnet header.

## **5. I²C addresses and Zephyr drivers**

Every peripheral has its own address, so the ESP32 can communicate with them individually over the shared wires.

| Device       | I²C address | Zephyr support                |
| ------------ | ----------- | ----------------------------- |
| BME280       | `0x76`      | Native driver                 |
| LTR559       | `0x23`      | Likely requires custom driver |
| LSM6DS3TR-C  | `0x6A`      | Compatible LSM6DSL driver     |
| SSD1306 OLED | `0x3C`      | Native driver                 |

The addresses are confirmed by Pimoroni's specifications and Adafruit's documentation.&#x20;

[image](https://www.google.com/s2/favicons?domain=https://shop.pimoroni.com\&sz=32)

Pimoroni+1



Zephyr directly supports the BME280 and SSD1306. Its own Seeed XIAO BLE Sense board configuration also uses the LSM6DSL driver for the LSM6DS3TR-C. I could not verify a native upstream LTR559 driver, so that sensor may require additional development.&#x20;

[image](https://www.google.com/s2/favicons?domain=https://docs.zephyrproject.org\&sz=32)

Zephyr Project Documentation+2



## **6. Recommended GitHub repository structure**

You can name your repository `zephyr-sensor-station`.

```
zephyr-sensor-station/
├── .gitignore
├── README.md
├── CMakeLists.txt
├── prj.conf
├── app.overlay
└── src/
    ├── main.c
    ├── sensors.c
    ├── sensors.h
    ├── display.c
    └── display.h
```

Your initial `CMakeLists.txt` could look like this:

```
cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})

project(sensor_station)

target_sources(app PRIVATE src/main.c)
```

Your initial `prj.conf` can enable the main hardware subsystems:

```
CONFIG_GPIO=y
CONFIG_I2C=y
CONFIG_SENSOR=y
CONFIG_DISPLAY=y
CONFIG_LOG=y
CONFIG_MAIN_STACK_SIZE=4096
```

You will then define your individual devices in `app.overlay`.

## **7. How to incorporate RTOS functionality**

To demonstrate the real-time operating system capabilities, you could eventually divide the project into three threads.

**Sensor thread**

Collect sensor readings every second

**Zephyr message queue**

Transfer sensor measurements between threads

**Display thread**

Receive measurements and update OLED

ENVIRONMENT

Temp

24.5 °C

Humidity

52%

Pressure

1013 hPa

**Optional input thread**

Use buttons to switch between sensor screens

Example architecture and illustrative sensor readings.

This will allow you to demonstrate threading, scheduling, inter-thread communication and hardware interfacing.

## **8. Recommended development order**

- Install Zephyr SDK and West.
- Build and flash the Zephyr Hello World sample onto the ESP32.
- Wire the Multi-Sensor Stick.
- Run an I²C scan.
- Read temperature, humidity and pressure using the BME280.
- Connect the OLED and display the measurements.
- Implement acceleration and gyroscope measurements.
- Implement light and proximity measurements.
- Separate the application into RTOS threads.
- Implement button and joystick controls if desired.

### **Useful documentation**

- [Zephyr Getting Started Guide](https://docs.zephyrproject.org/latest/develop/getting_started/index.html?utm_source=chatgpt.com)
- [Zephyr BME280 example](https://docs.zephyrproject.org/latest/samples/sensor/bme280/README.html?utm_source=chatgpt.com)
- [Pimoroni Multi-Sensor Stick specifications](https://shop.pimoroni.com/products/multi-sensor-stick?utm_source=chatgpt.com)
- [Adafruit OLED Bonnet documentation and schematic](https://learn.adafruit.com/adafruit-128x64-oled-bonnet-for-raspberry-pi?utm_source=chatgpt.com)

**My recommendation:** Start by displaying temperature, humidity and pressure on the OLED. Once that works, incorporate the other sensors and RTOS threads.

One thing I would like to confirm before you physically connect everything: **which exact ESP32 model do you have?** Is it an ESP32-WROOM-32, ESP32-S3, ESP32-C3, or another version? You can also send me a picture of the board, and I can identify the correct physical pins. The wiring above assumes the standard ESP32 DevKitC and has not been physically tested on your equipment.

## Can I use C++ for this project instead? Are there any downsides to doing this?

**Yes, you can absolutely use C++ for this project.** Zephyr RTOS officially supports both C and C++ for application development. If you're already comfortable with C++, I would encourage you to use it.

You can still access Zephyr's hardware drivers, I²C communication, threads, semaphores and message queues from C++.

## **1. C vs. C++ for your project**

| Feature                       | C                        | C++                             |
| ----------------------------- | ------------------------ | ------------------------------- |
| Zephyr compatibility          | Native                   | Officially supported            |
| Object-oriented programming   | No                       | Yes                             |
| Memory management             | Manual                   | Manual and automatic techniques |
| Hardware access               | Excellent                | Excellent                       |
| Memory overhead               | Generally low            | Depends on features used        |
| Code organization             | Functions and structures | Classes and objects             |
| Zephyr tutorials and examples | More common              | Less common                     |
| Performance                   | Excellent                | Comparable to C                 |

## **2. Advantages of using C++**

Because your project involves multiple sensors and a display, C++ allows you to organize your code into separate classes.

For example:

**SensorStation**

Main application controller

**SensorManager**

Read measurements

**DisplayManager**

Update OLED

**InputManager**

Handle buttons

This gives you:

- **Encapsulation:** Each class handles its own responsibilities.
- **Modularity:** You can modify the display code without changing the sensor code.
- **Reusability:** You can reuse classes in future embedded projects.
- **Maintainability:** Your project is easier to expand and debug.
- **Stronger type safety:** The compiler can catch additional types of programming errors.

## **3. Downsides of using C++**

There are a few disadvantages, particularly in embedded systems.

### **Increased memory usage**

Features such as exceptions, dynamic memory allocation, runtime type information (RTTI) and certain standard library components can increase RAM and flash usage.

However, simply using classes does not necessarily introduce significant overhead.

### **Limited standard library support**

Zephyr does not support every conventional C++ feature. In particular, you should use Zephyr's own threading and synchronization APIs instead of OS-dependent C++ equivalents.&#x20;

[image](https://www.google.com/s2/favicons?domain=https://docs.zephyrproject.org\&sz=32)

docs.zephyrproject.org



| Instead of                      | Use                 |
| ------------------------------- | ------------------- |
| `std::thread`                   | `k_thread_create()` |
| `std::mutex`                    | `k_mutex`           |
| `std::this_thread::sleep_for()` | `k_sleep()`         |
| Unbounded dynamic queues        | `k_msgq`            |

### **Real-time predictability**

Frequent dynamic memory allocation can introduce unpredictable execution times and memory fragmentation.

For an RTOS project, I recommend favoring fixed-size buffers, preallocated objects and predictable execution times.

### **Fewer examples**

Most Zephyr drivers, samples and tutorials are written in C. You may occasionally need to adapt examples to C++.

Zephyr also recommends keeping low-level kernel, driver and system initialization code in C.&#x20;

[image](https://www.google.com/s2/favicons?domain=https://docs.zephyrproject.org\&sz=32)

docs.zephyrproject.org



## **4. How to enable C++ in Zephyr**

Add the following to your `prj.conf`:

```
# C++ support
CONFIG_CPP=y
CONFIG_STD_CPP17=y

# Hardware support
CONFIG_GPIO=y
CONFIG_I2C=y
CONFIG_SENSOR=y
CONFIG_DISPLAY=y
CONFIG_LOG=y

CONFIG_MAIN_STACK_SIZE=4096
```

If you need standard library components such as `std::string` or `std::vector`, you can additionally enable the GNU C++ standard library when using the Zephyr SDK:

```
CONFIG_GLIBCXX_LIBCPP=y
```

You don't necessarily need that for basic object-oriented programming.&#x20;

[image](https://www.google.com/s2/favicons?domain=https://docs.zephyrproject.org\&sz=32)

docs.zephyrproject.org



Update your `CMakeLists.txt`:

```
cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})

project(sensor_station)

target_sources(app PRIVATE src/main.cpp)
```

Your initial `main.cpp` could be:

```
#include <zephyr/kernel.h>

class SensorStation {
public:
    void run() {
        while (true) {
            printk("Sensor station running\n");
            k_sleep(K_SECONDS(1));
        }
    }
};

int main() {
    SensorStation station;
    station.run();

    return 0;
}
```

This is a minimal example to demonstrate C++ working with Zephyr's kernel API, rather than a complete sensor implementation.

## **5. Updated repository structure**

```
zephyr-sensor-station/
├── .gitignore
├── README.md
├── CMakeLists.txt
├── prj.conf
├── app.overlay
├── include/
│   ├── SensorManager.hpp
│   ├── DisplayManager.hpp
│   └── InputManager.hpp
└── src/
    ├── main.cpp
    ├── SensorManager.cpp
    ├── DisplayManager.cpp
    └── InputManager.cpp
```

When creating your GitHub repository, select the **C++&#x20;**`.gitignore`**&#x20;template** instead of C. You can still use the customized Zephyr `.gitignore` I provided earlier.

Your hardware wiring and Devicetree configuration remain exactly the same.

## **6. My recommendation**

For your particular project, I would use:

- **Language:** C++17
- **Operating system:** Zephyr RTOS
- **Build system:** CMake and West
- **Communication protocol:** I²C
- **Programming approach:** Object-oriented programming
- **Multithreading:** Native Zephyr kernel APIs

Use C++ for your application logic and Zephyr's existing C drivers for hardware communication.

This gives you the benefits of object-oriented programming without sacrificing the advantages of embedded real-time development. For a sensor project of this size, the disadvantages of C++ should be quite manageable.

[Official Zephyr C++ language support documentation](https://docs.zephyrproject.org/latest/develop/languages/cpp/index.html?utm_source=chatgpt.com)


## So how would I wire things up if I wanted to connect all the OLED Bonnet's buttons?

You can connect **all seven button inputs on the Adafruit OLED Bonnet** directly to the ESP32 while keeping the display and Multi-Sensor Stick connected through I²C.

Each button requires one additional GPIO connection.

## **1. OLED Bonnet controls**

[Adafruit OLED-dækselpakke til Raspberry Pi Zero - Inkluderer Pi Zero W - Opencircuit](https://images.openai.com/static-rsc-4/oqNI2mhcQjQQIUqtFddiUchDRL8MhwCnZBXrc_j0XmxSG8IqK653eVv9wJ9PTSrezBNFyLoZWkV9dNbFHYPb50g71jgkcU5jcHuLUpLIQ8ktl-y39wRYIi89YOdC2URfjxpB5nEkv2iRk5ylHmZ50ad0R-rFjZrbUFQU8mrph7o?purpose=inline)

[opencircuit.dk](https://opencircuit.dk/product/oled-bonnet-pack-raspberry-pi-zero-includes-pi?utm_source=chatgpt.com)

**Five-way joystick**

- Up
- Down
- Left
- Right
- Center press

**Push buttons**

- Button A (#5)
- Button B (#6)

All seven inputs are active-low, meaning that pressing a button connects its signal to ground.&#x20;

[image](https://www.google.com/s2/favicons?domain=https://learn.adafruit.com\&sz=32)

Adafruit Learning System



## **2. Complete wiring table**

Assuming you have a standard ESP32-WROOM-32 DevKit, I recommend the following pin assignments.

| OLED Bonnet function | Raspberry Pi GPIO | Bonnet physical pin | ESP32 pin |
| -------------------- | ----------------- | ------------------- | --------- |
| Power                | 3.3V              | 1                   | 3V3       |
| Ground               | GND               | 6                   | GND       |
| SDA                  | GPIO2             | 3                   | GPIO21    |
| SCL                  | GPIO3             | 5                   | GPIO22    |
| Button A             | GPIO5             | 29                  | GPIO25    |
| Button B             | GPIO6             | 31                  | GPIO26    |
| Joystick Up          | GPIO17            | 11                  | GPIO27    |
| Joystick Down        | GPIO22            | 15                  | GPIO32    |
| Joystick Left        | GPIO27            | 13                  | GPIO33    |
| Joystick Right       | GPIO23            | 16                  | GPIO18    |
| Joystick Center      | GPIO4             | 7                   | GPIO19    |

The Bonnet assignments come from Adafruit's documentation and the Raspberry Pi header pinout. The ESP32 assignments are my proposed choices, avoiding boot-strapping pins and pins without internal pull-up resistors.&#x20;

[image](https://www.google.com/s2/favicons?domain=https://learn.adafruit.com\&sz=32)

Adafruit Learning System+2



## **3. OLED Bonnet header wiring diagram**

Power

SDA

SCL

Buttons

Ground

Logical 40-pin Bonnet header layout. Locate the physical pin 1 marker before wiring, especially when viewing the connector from underneath.

## **4. Connecting the Multi-Sensor Stick**

Its wiring stays exactly the same.

| Pimoroni Multi-Sensor Stick | ESP32  |
| --------------------------- | ------ |
| 3.3V                        | 3V3    |
| GND                         | GND    |
| SDA                         | GPIO21 |
| SCL                         | GPIO22 |

Both the OLED and sensor stick share the same I²C bus.

In total, you will use **nine ESP32 GPIO pins**: two for I²C and seven for the buttons, plus power and ground connections.

## **5. How the button circuitry works**

Press button

Released

Interactive demonstration of an active-low button circuit.

You can enable the ESP32's internal pull-up resistors using Zephyr, so external resistors should not be necessary for the selected GPIO pins.

| Button state | Voltage            | Physical logic |
| ------------ | ------------------ | -------------- |
| Released     | Approximately 3.3V | HIGH           |
| Pressed      | Approximately 0V   | LOW            |

## **6. Configuring the buttons in Zephyr**

Add these settings to your `prj.conf`:

```
CONFIG_GPIO=y
CONFIG_INPUT=y
```

Then add a `gpio-keys` node to your existing `app.overlay`:

```
#include <zephyr/dt-bindings/gpio/gpio.h>
#include <zephyr/dt-bindings/input/input-event-codes.h>

/ {
    bonnet_buttons {
        compatible = "gpio-keys";
        debounce-interval-ms = <30>;

        button_a {
            gpios = <&gpio0 25
                (GPIO_PULL_UP | GPIO_ACTIVE_LOW)>;
            zephyr,code = <INPUT_KEY_A>;
        };

        button_b {
            gpios = <&gpio0 26
                (GPIO_PULL_UP | GPIO_ACTIVE_LOW)>;
            zephyr,code = <INPUT_KEY_B>;
        };

        joystick_up {
            gpios = <&gpio0 27
                (GPIO_PULL_UP | GPIO_ACTIVE_LOW)>;
            zephyr,code = <INPUT_KEY_UP>;
        };

        joystick_down {
            gpios = <&gpio1 0
                (GPIO_PULL_UP | GPIO_ACTIVE_LOW)>;
            zephyr,code = <INPUT_KEY_DOWN>;
        };

        joystick_left {
            gpios = <&gpio1 1
                (GPIO_PULL_UP | GPIO_ACTIVE_LOW)>;
            zephyr,code = <INPUT_KEY_LEFT>;
        };

        joystick_right {
            gpios = <&gpio0 18
                (GPIO_PULL_UP | GPIO_ACTIVE_LOW)>;
            zephyr,code = <INPUT_KEY_RIGHT>;
        };

        joystick_center {
            gpios = <&gpio0 19
                (GPIO_PULL_UP | GPIO_ACTIVE_LOW)>;
            zephyr,code = <INPUT_KEY_ENTER>;
        };
    };
};
```

**Important:** Zephyr divides the original ESP32 GPIO pins into two ports. GPIO32 is represented by `&gpio1 0`, and GPIO33 by `&gpio1 1`. This is not a typo.&#x20;

[image](https://www.google.com/s2/favicons?domain=https://www.zephyrproject.org\&sz=32)

Zephyr Project



The `gpio-keys` driver also handles button debouncing and generates input events.&#x20;

[image](https://www.google.com/s2/favicons?domain=https://docs.zephyrproject.org\&sz=32)

Zephyr Project Documentation



## **7. What I would use the buttons for**

You could turn your project into an interactive sensor dashboard.

ENVIRONMENT

Temp: 24.5 °C

Humidity: 52%

Press: 1013 hPa

1/3&#x20;

AB

Interactive concept using simulated sensor readings. Try the joystick and buttons.

| Control               | Suggested functionality   |
| --------------------- | ------------------------- |
| Joystick Up / Left    | Previous sensor screen    |
| Joystick Down / Right | Next sensor screen        |
| Joystick Center       | Pause/resume measurements |
| Button A              | Toggle Celsius/Fahrenheit |
| Button B              | Return to main screen     |

This would also give you a good opportunity to implement event-driven programming in Zephyr using a dedicated input handler, sensor thread and display thread.

**Before wiring:** These assignments assume a classic ESP32-WROOM-32 DevKit, with the selected pins available and no conflicting SPI or other peripheral configurations. I have verified the pin mappings against the documentation, but have not physically tested the circuit or compiled the overlay on your board.