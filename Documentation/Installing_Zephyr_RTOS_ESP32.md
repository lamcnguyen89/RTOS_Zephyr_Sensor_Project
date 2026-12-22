# Installing Zephyr RTOS on ESP32

This guide sets up an Ubuntu development computer, builds Zephyr together with a Hello World application, and flashes that firmware onto the Inland ESP32 board described in [ESP32 Specifications](ESP32_Specifications.md). Zephyr runs on the ESP32; Ubuntu hosts the tools used to build and upload it.

## 1. Hardware and software assumptions

| Item | Used in this guide |
| --- | --- |
| Computer | Native Ubuntu 24.04 LTS, x86-64, with Internet access and administrator access for package installation |
| Also supported by the selected Zephyr release | Ubuntu 22.04 LTS, provided the tool versions below are met |
| Board | Inland ESP32 core board with an ESP-WROOM-32 module |
| USB interface | CP2102-GMR USB-to-UART bridge |
| Zephyr board target | `esp32_devkitc/esp32/procpu` |
| Zephyr release | `v4.2.0`, deliberately pinned for consistent instructions; not a claim that it is the newest release |
| Zephyr SDK | `0.17.2`, the version specified by this Zephyr release |
| Initial application | `samples/hello_world` |
| Serial console | 115200 baud, 8 data bits, no parity, 1 stop bit, no flow control |

Use a USB **data** cable that fits the board and a reliable USB power source. The board specifications call for a supply capable of at least 500 mA. Disconnect sensors and other external wiring for the first flash and boot test.

The DevKitC target is a starting point for this ESP-WROOM-32 board, rather than an Inland-specific board definition. It assumes 4 MiB of flash. The local specifications do not state flash capacity, so check it in step 5 before flashing. Leave external PSRAM disabled for this WROOM module. The selected target's device tree also contains WROVER-specific pin reservations; review those before using GPIO16 or GPIO17 in later sensor work.

Allow several gigabytes of free disk space for Zephyr, its modules, the SDK, and builds. The full SDK installs compilers for multiple architectures and can require substantially more space. Run the commands in order in Bash, stopping to resolve any errors.

The version-specific basis for this guide is Zephyr's [v4.2.0 getting-started guide](https://github.com/zephyrproject-rtos/zephyr/blob/v4.2.0/doc/develop/getting_started/index.rst), [ESP32 board documentation](https://github.com/zephyrproject-rtos/zephyr/blob/v4.2.0/boards/espressif/esp32_devkitc/doc/index.rst), and [SDK version file](https://github.com/zephyrproject-rtos/zephyr/blob/v4.2.0/SDK_VERSION).

## 2. Install Ubuntu dependencies

Open a terminal and install the build tools and a serial terminal:

```bash
sudo apt update
sudo apt install --no-install-recommends \
  git cmake ninja-build gperf ccache dfu-util device-tree-compiler \
  wget python3-dev python3-venv python3-tk xz-utils file make \
  gcc gcc-multilib g++-multilib libsdl2-dev libmagic1 \
  usbutils picocom
```

On an ARM64 Ubuntu computer, omit `gcc-multilib` and `g++-multilib`, which are not available for that architecture. The SDK installer must also have a compatible host package.

Check the installed tools:

```bash
cmake --version
python3 --version
dtc --version
```

For Zephyr 4.2.0, the minimum versions are CMake **3.20.5**, Python **3.10**, and Devicetree Compiler **1.4.6**. These requirements belong to the pinned release; newer Zephyr versions may require newer tools.

## 3. Create a Python environment and download Zephyr

Use `~/zephyrproject` as a separate SDK/source workspace so downloaded dependencies do not become part of this sensor project's repository. These instructions assume that location is not already an initialized west workspace. If it is, choose another directory and substitute it consistently throughout the guide.

```bash
python3 -m venv ~/zephyrproject/.venv
source ~/zephyrproject/.venv/bin/activate
python -m pip install --upgrade pip
python -m pip install west

west init -m https://github.com/zephyrproject-rtos/zephyr \
  --mr v4.2.0 ~/zephyrproject
cd ~/zephyrproject
west update
west zephyr-export
west packages pip --install
```

`west` manages Zephyr's source workspace, builds, and flashing. `west update` downloads the module revisions selected by the release. `west zephyr-export` registers this checkout with CMake.

Keep Python packages inside the virtual environment; do not use `sudo pip` or `sudo west`. Activate the environment again whenever you open a new terminal:

```bash
source ~/zephyrproject/.venv/bin/activate
```

## 4. Install the SDK and Espressif binary dependencies

```bash
cd ~/zephyrproject/zephyr
west sdk install --version 0.17.2
west blobs fetch hal_espressif
```

The SDK supplies the cross compiler needed for the ESP32's Xtensa CPU. With the default destination, it installs under `~/zephyr-sdk-0.17.2`, unless that SDK version is already installed elsewhere. The installer registers it for discovery by the build system. To inspect options for installing only selected toolchains, run `west sdk install --help`.

The Espressif HAL uses binary dependencies, including Wi-Fi and Bluetooth libraries. Fetch them after `west update`, as directed by the [ESP32 board prerequisites](https://github.com/zephyrproject-rtos/zephyr/blob/v4.2.0/boards/espressif/esp32_devkitc/doc/index.rst). A separate Arduino IDE or standalone ESP-IDF installation is not required for this workflow.

## 5. Connect the board and enable serial access

Connect the board to Ubuntu over USB. The CP2102 normally uses Linux's built-in `cp210x` driver and appears as `/dev/ttyUSB0`, although the number can change when other serial devices are connected.

```bash
lsusb
ls -l /dev/serial/by-id/
sudo dmesg | tail -n 30
```

Look for the Silicon Labs/CP210x device and its assigned `ttyUSB` port. A `/dev/serial/by-id/` symlink is useful for identifying the same board across reconnects. If the directory does not exist, inspect the kernel messages for a driver or USB connection problem.

Add your Ubuntu user to the serial-access group:

```bash
sudo usermod -aG dialout "$USER"
```

**Log out of the Ubuntu desktop session and log back in** to apply the new membership. Then open a terminal, restore the environment, and select the port found above:

```bash
groups
source ~/zephyrproject/.venv/bin/activate
cd ~/zephyrproject/zephyr
export ESP32_PORT=/dev/ttyUSB0
ls -l "$ESP32_PORT"
```

Confirm `dialout` appears in the `groups` output. Replace `/dev/ttyUSB0` if your board has a different port. Set `ESP32_PORT` again in each new terminal; alternatively, use the board's full `/dev/serial/by-id/...` path as its value.

Check the chip and flash capacity without writing firmware:

```bash
python -m esptool --chip esp32 --port "$ESP32_PORT" flash_id
```

Expect identification of an ESP32 and a detected flash size of **4 MB** for the default target configuration. If the command cannot connect, use the BOOT/EN procedure in step 7. If the capacity differs, resolve the board's flash and partition configuration before using the build below; changing the flashing tool's size setting alone does not update Zephyr's memory layout.

## 6. Build Hello World

Hello World verifies the compiler, upload path, and serial console without requiring an LED or any sensors. The selected board definition has no `led0` alias, so the generic Blinky sample is not the best first test.

```bash
cd ~/zephyrproject/zephyr
west build -p always -d build/esp32-hello \
  -b esp32_devkitc/esp32/procpu --no-sysbuild samples/hello_world \
  -- -DCONFIG_ESP_SPIRAM=n
```

Here, `procpu` selects the primary CPU, `-p always` recreates this build directory, and `CONFIG_ESP_SPIRAM=n` explicitly disables external RAM. `--no-sysbuild` selects the board's default simple-boot workflow. This produces a standalone Zephyr application image; MCUboot is a separate setup if bootloader features are needed later.

The expected output files include:

```text
~/zephyrproject/zephyr/build/esp32-hello/zephyr/zephyr.elf
~/zephyrproject/zephyr/build/esp32-hello/zephyr/zephyr.bin
```

Wait for the build to finish successfully before flashing. The [v4.2.0 board definition](https://github.com/zephyrproject-rtos/zephyr/blob/v4.2.0/boards/espressif/esp32_devkitc/esp32_devkitc_procpu.dts) defines UART0 at 115200 baud and the hardware defaults used here.

## 7. Flash Zephyr onto the ESP32

Flashing replaces the existing application on the board. Close any serial monitor first so it does not hold the port open.

```bash
cd ~/zephyrproject/zephyr
west flash -d build/esp32-hello --runner esp32 \
  --esp-device "$ESP32_PORT" --esp-baud-rate 115200
```

This deliberately uses a conservative upload speed. The `esp32` runner invokes the flashing tool with the image addresses selected by the build, so there is no need to guess offsets or manually upload `zephyr.bin`.

Most boards enter the ROM download mode automatically. If flashing stalls at `Connecting...` or reports a connection timeout:

1. Hold the board's **BOOT** button (GPIO0).
2. Press and release **EN/RESET** while continuing to hold BOOT.
3. Start the flash command, or let an already-running connection attempt continue.
4. Release BOOT once the upload begins.
5. After flashing finishes, release BOOT and press EN/RESET if the application does not start automatically.

These button functions are described in Espressif's [DevKitC hardware guide](https://docs.espressif.com/projects/esp-idf/en/v5.0/esp32/get-started/get-started-devkitc.html). Inland board labels or automatic-reset wiring may differ.

## 8. Verify Zephyr is running

Open the serial console:

```bash
picocom --baud 115200 --flow n "$ESP32_PORT"
```

Press **EN/RESET** after the terminal opens, because Hello World prints its message once at startup. Expect a Zephyr boot banner and a line beginning with:

```text
Hello World! esp32_devkitc
```

The banner version and the board-name suffix may vary. ESP32 ROM messages before the Zephyr banner are normal. Seeing the Hello World message confirms the firmware booted successfully. To exit picocom, press **Ctrl+A**, then **Ctrl+X**. Exit it before flashing again.

## 9. Resume work in a new terminal

The Ubuntu packages, SDK, and source workspace persist. Restore the Python environment and port selection, then rebuild and flash as needed:

```bash
source ~/zephyrproject/.venv/bin/activate
cd ~/zephyrproject/zephyr
export ESP32_PORT=/dev/ttyUSB0

west build -d build/esp32-hello
west flash -d build/esp32-hello --runner esp32 \
  --esp-device "$ESP32_PORT" --esp-baud-rate 115200
picocom --baud 115200 --flow n "$ESP32_PORT"
```

Use the full pristine-build command in step 6 when changing the board or initial configuration. You do not need to repeat `west init`. After intentionally updating workspace modules with `west update`, repeat `west packages pip --install` and `west blobs fetch hal_espressif` before rebuilding. Keep the Zephyr release pinned unless you intend to migrate the project.

## 10. Troubleshooting

| Symptom | What to check |
| --- | --- |
| `west: command not found` | Activate `~/zephyrproject/.venv`; check `python -m pip show west`. |
| `externally-managed-environment` from pip | Use the virtual environment in step 3 rather than Ubuntu's system Python. |
| Unknown west command such as `build` or `sdk` | Change into `~/zephyrproject/zephyr`; confirm `west update` and Python dependency installation completed. |
| No `/dev/ttyUSB*` device | Try another data cable or USB port; inspect `lsusb` and `sudo dmesg`. If the driver is missing from the loaded modules, try `sudo modprobe cp210x`, then reconnect. For a VM, pass the USB device through to Ubuntu. |
| `Permission denied` opening the serial port | Confirm active `dialout` membership after logging out and back in. Check permissions on the selected port. |
| Port busy or intermittent connection | Close picocom, Arduino serial monitors, and other terminals. `fuser "$ESP32_PORT"` can identify a process using the device. |
| Upload timeout or failed packet transfer | Use BOOT/EN as described above; retain 115200 upload baud, use a reliable cable, and remove external wiring. |
| SDK or Xtensa compiler not found | Repeat step 4 and inspect `west sdk list`. Check whether old `ZEPHYR_SDK_INSTALL_DIR` or `ZEPHYR_TOOLCHAIN_VARIANT` environment settings point to another toolchain. |
| Missing Espressif libraries/blobs | Run `west blobs fetch hal_espressif` inside the workspace, then rebuild. |
| PSRAM initialization error | Rebuild using step 6, which explicitly disables external RAM for this WROOM board. |
| No Hello World output | Verify the selected port and 115200 console baud; press EN with BOOT released after opening the terminal. Check the complete boot log if it keeps resetting. |
| Brownout or repeated resets | Check USB power and the cable; test with external peripherals disconnected. |
| Blinky fails with an `led0` error | Use Hello World first. A later Blinky application needs a real LED connection and a matching device-tree alias. |

Once Hello World runs, the next step is to create the sensor application and describe its actual wiring in a device-tree overlay. Keep the Inland pinout as the hardware reference when adapting the generic board target.

These instructions were checked against the linked release sources. Building and flashing on the physical Inland board remain the final validation steps.

