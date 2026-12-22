## I'm still confused on the workflow for working RTOS Zephyr on the ESP32. Say I wanted to build RTOS Zephyr to use the 128x64 Adafruit OLED screen and have sensor readings from the Pimoroni Sensor stick be displayed on the screen, what would be the process of creating the program to flashing it onto the ESP32? I'm a complete beginner

**You write the program on your computer, build it together with Zephyr, and upload the resulting firmware to the ESP32 over USB.** Once uploaded, the ESP32 runs it whenever it powers on.

You normally rebuild **Zephyr and your application together** each time you change the program. Zephyr’s build tools combine the operating system, drivers, and your code into the firmware. [Zephyr application documentation](https://docs.zephyrproject.org/4.2.0/develop/application/index.html)

For your sensor display, the workflow looks like this:

```text
On your computer:
Write code + describe wiring + enable drivers
                      ↓
                 Build firmware
                      ↓ USB
On the ESP32:
Run Zephyr → read sensor → update OLED → repeat
```

**1. Get a simple program running first**

Before connecting the sensor stick or OLED, get Zephyr’s **Hello World** example running on the ESP32. Its only job is to print a message back to your computer through USB.

This verifies that your compiler, USB connection, flashing tools, and board configuration work.

Your repository already has an [installation guide](D:/SoftwareDev/RTOS_Zephyr_Sensor_Project/Documentation/Installing_Zephyr_RTOS_ESP32.md) for this. It uses Zephyr **4.2.0**, an ESP-WROOM-32 board, and an Ubuntu development computer.

**The commands below follow that Ubuntu setup and run in Bash.** Your current workspace is in Windows PowerShell, so don’t paste these commands directly into PowerShell. Windows can also host Zephyr tools, but that requires a different setup; WSL additionally needs access to the USB device.

**2. Connect the peripherals**

Your ESP32 communicates with the sensor stick and OLED using **I²C**: a connection where several devices share two signal wires.

| Connection | Purpose                                          |
| ---------- | ------------------------------------------------ |
| SDA        | Carries data                                     |
| SCL        | Provides the communication clock                 |
| GND        | Shared electrical reference                      |
| Power      | Supplies each peripheral at its required voltage |

Conceptually:

```text
ESP32 SDA ─── Sensor stick SDA ─── OLED SDA
ESP32 SCL ─── Sensor stick SCL ─── OLED SCL
ESP32 GND ─── Sensor stick GND ─── OLED GND
```

Each device has an address, so the ESP32 can choose which one to talk to.

Your stick contains three sensor chips: BME280 for temperature/humidity/pressure, LTR559 for light/proximity, and LSM6DS3TR-C for motion. Start with **temperature and humidity from the BME280**. [Pimoroni specifications](https://shop.pimoroni.com/products/multi-sensor-stick)

One detail specific to your hardware: your project lists the **Adafruit OLED Bonnet**, which has a Raspberry Pi header. Its header numbers are not ESP32 GPIO numbers. Your local notes also flag an unresolved power-connection detail, so check the Bonnet schematic and orientation before wiring its power pins. Keep the ESP32’s I²C signals at 3.3 V. [Adafruit schematic and design files](https://learn.adafruit.com/adafruit-128x64-oled-bonnet-for-raspberry-pi/downloads)

**3. Create your application folder**

Inside your project, create a separate folder for your program:

```text
RTOS_Zephyr_Sensor_Project/
├── app/
│   ├── CMakeLists.txt
│   ├── prj.conf
│   ├── app.overlay
│   └── src/
│       └── main.c
├── zephyr/          ← downloaded Zephyr source
└── scripts/
```

These four application files answer different questions:

| File             | What you put in it                                               |
| ---------------- | ---------------------------------------------------------------- |
| `CMakeLists.txt` | Which source files to compile                                    |
| `prj.conf`       | Which Zephyr software features to enable                         |
| `app.overlay`    | Which hardware is connected, its addresses, and GPIO assignments |
| `src/main.c`     | What your program does                                           |

Zephyr automatically looks for `prj.conf` and `app.overlay` in your application folder. [Application file documentation](https://docs.zephyrproject.org/4.2.0/develop/application/index.html)

For example, these are **starting configuration options**, not a complete application:

```ini
CONFIG_I2C=y
CONFIG_SENSOR=y
CONFIG_BME280=y
CONFIG_DISPLAY=y
CONFIG_SSD1306=y
CONFIG_CHARACTER_FRAMEBUFFER=y
```

The overlay must then describe the actual I²C wiring, BME280, and 128×64 display. Enabling a driver alone doesn’t tell Zephyr where you connected the device.

**4. Write the program’s behavior**

Your first program can do everything sequentially:

```text
Check that the sensor and display initialized successfully

Repeat:
    Read temperature and humidity
    Turn the readings into text
    Draw that text on the OLED
    Wait one second
```

An example screen would be:

```text
Temperature
23.4 C

Humidity
45.2 %
```

Zephyr has a [BME280 example](https://docs.zephyrproject.org/4.2.0/samples/sensor/bme280/README.html) for reading measurements and a [character framebuffer example](https://docs.zephyrproject.org/latest/samples/subsys/display/cfb/README.html) for displaying text. Those provide the two main pieces of your application.

**You don’t need multiple threads to start using an RTOS.** Zephyr already provides a main thread, device drivers, and timing services. A call such as `k_sleep(K_SECONDS(1))` pauses your thread while Zephyr manages the processor.

**5. Build the firmware**

Once those application files are complete, open an Ubuntu terminal at your project root and activate the environment:

```bash
source scripts/Zephyr_RTOS_Install.sh --env
```

Then build:

```bash
west build -p always -d build/sensor-display \
  -b esp32_devkitc/esp32/procpu --no-sysbuild app \
  -- -DCONFIG_ESP_SPIRAM=n
```

Here:

- `west` is Zephyr’s command-line tool.
- `build` compiles your program and Zephyr.
- `-b` selects the target board.
- `app` selects your application folder.
- `-d` selects where the generated firmware goes.

That board target follows your existing guide; its flash size and pin configuration still need to match your particular Inland board.

**6. Flash it onto the ESP32**

Connect the ESP32 using a USB data cable, close any serial monitor, and run:

```bash
west flash -d build/sensor-display --runner esp32 \
  --esp-device /dev/ttyUSB0 --esp-baud-rate 115200
```

Replace `/dev/ttyUSB0` with your board’s actual Ubuntu serial port.

**Flashing writes the new firmware into the ESP32’s persistent memory**, replacing its previous application. The build tools supply the correct upload addresses.

After reset, the ESP32 starts Zephyr and your program.

**7. Read its diagnostic messages**

Open the serial monitor:

```bash
picocom --baud 115200 --flow n /dev/ttyUSB0
```

Press the board’s **EN/RESET** button to see startup messages. Your code should print useful information such as “sensor ready” or “display initialization failed.”

Exit picocom with **Ctrl+A, then Ctrl+X** before flashing again.

After a code change, your normal cycle becomes:

```bash
west build -d build/sensor-display
west flash -d build/sensor-display --runner esp32 \
  --esp-device /dev/ttyUSB0 --esp-baud-rate 115200
```

You don’t reinstall the development tools for each change.

For this project, work through these milestones in order:

1. **Hello World appears on the computer.**
2. **BME280 readings appear on the computer.**
3. **A fixed “Hello” appears on the OLED.**
4. **Live BME280 readings appear on the OLED.**
5. Add light, motion, and button controls after checking their driver support in your chosen Zephyr release.

Each milestone gives you one working piece to build on, making problems much easier to locate.
