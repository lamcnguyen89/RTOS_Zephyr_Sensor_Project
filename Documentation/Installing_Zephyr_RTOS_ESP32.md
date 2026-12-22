# Installing Zephyr RTOS on ESP32

This guide sets up an Ubuntu development computer, builds Zephyr together with a Hello World application, and flashes that firmware onto the Inland ESP32 board described in [ESP32 Specifications](ESP32_Specifications.md). Zephyr runs on the ESP32; Ubuntu hosts the tools used to build and upload it.

## Automated installation

From this project's root directory, connect the ESP32 with a USB data cable, close other serial monitors, and run:

```bash
./scripts/Zephyr_RTOS_Install.sh
```

Run as your normal user. The script invokes `sudo` for Ubuntu packages and serial-group setup, then uses this project root as the west workspace. Zephyr is cloned into `zephyr/`, Python packages are installed into `.venv/`, and the SDK is installed into `zephyr-sdk-0.17.2/`. It adds the Ubuntu updates repository if missing, downloads the pinned release and SDK, builds Hello World, checks for 4 MiB flash, and flashes the board. **Flashing replaces the existing board application.** The installer is self-contained; its Python requirements are in `requirements-esp32.txt` at the project root.

Blob downloads retry automatically until they succeed, with waits capped at 30 seconds. Completed files are reused. Press **Ctrl+C** to stop; otherwise the installer continues to the build once all blobs have downloaded.

It automatically selects a single CP210x USB adapter. To select a port explicitly:

```bash
./scripts/Zephyr_RTOS_Install.sh --port /dev/ttyUSB0
```

The script resets the board and listens for both the Zephyr boot banner and `Hello World! esp32_devkitc` at 115200 baud. If automatic reset does not work, release BOOT and press EN/RESET while verification is listening. It exits unsuccessfully if verification times out; a completed flash alone is not reported as success. Installation and serial logs are saved in `install-logs/` in the project root.

If it adds `dialout` membership but cannot access the port yet, log out of Ubuntu and back in, then rerun. Existing matching workspaces and SDK installations are reused; a checkout with a different Zephyr release or tracked changes is rejected rather than overwritten. The `build/esp32-hello` directory is recreated on every run.

Useful options:

```bash
./scripts/Zephyr_RTOS_Install.sh --help
# Prepare tools and build without accessing hardware:
./scripts/Zephyr_RTOS_Install.sh --build-only
# After system setup, rerun without APT or group changes:
./scripts/Zephyr_RTOS_Install.sh --skip-system-packages --port /dev/ttyUSB0
# Allow more time for a manual reset:
./scripts/Zephyr_RTOS_Install.sh --timeout 90
```

Generated project-root folders (all ignored by Git):

| Folder | Contents |
| --- | --- |
| `zephyr/` | Zephyr source checkout |
| `modules/`, `bootloader/`, `tools/` | Dependencies fetched by west |
| `.west/` | Workspace metadata |
| `.venv/` | Python virtual environment |
| `zephyr-sdk-0.17.2/` | SDK, ESP32 compiler, and host tools |
| `build/` | Firmware build output |
| `.cache/` | Downloads, pip/compiler caches, temporary files, and local west global-config file |
| `install-logs/` | Installer and serial verification logs |

Only Ubuntu package management and system serial-group setup operate outside the project. The installer no longer accepts `--workspace`; it determines the project root from its own location. Existing installations under your home directory are left untouched and are not reused. Recreate the Python environment locally instead of moving an old virtual environment, whose scripts contain absolute paths.

The manual procedure follows below. The automated installer performs package installation without an additional APT confirmation prompt, preserves existing package holds, and rejects package transactions that would remove installed packages.

## 1. Hardware and software assumptions

| Item | Used in this guide |
| --- | --- |
| Computer | Native Ubuntu 22.04 LTS (Jammy), x86-64, with Internet access and administrator access for package installation |
| Also supported by the selected Zephyr release | Ubuntu 24.04 LTS, provided the tool versions below are met |
| Board | Inland ESP32 core board with an ESP-WROOM-32 module |
| USB interface | CP2102-GMR USB-to-UART bridge |
| Zephyr board target | `esp32_devkitc/esp32/procpu` |
| Zephyr release | `v4.2.0`, deliberately pinned for consistent instructions; not a claim that it is the newest release |
| Zephyr SDK | `0.17.2`, the version specified by this Zephyr release |
| Initial application | `samples/hello_world` |
| Serial console | 115200 baud, 8 data bits, no parity, 1 stop bit, no flow control |

Use a USB **data** cable that fits the board and a reliable USB power source. The board specifications call for a supply capable of at least 500 mA. Disconnect sensors and other external wiring for the first flash and boot test.

The DevKitC target is a starting point for this ESP-WROOM-32 board, rather than an Inland-specific board definition. It assumes 4 MiB of flash. The local specifications do not state flash capacity, so check it in step 5 before flashing. Leave external PSRAM disabled for this WROOM module. The selected target's device tree also contains WROVER-specific pin reservations; review those before using GPIO16 or GPIO17 in later sensor work.

Allow several gigabytes of free disk space for Zephyr, its modules, the SDK, and builds. This installer downloads the ESP32 toolchain rather than compilers for every architecture. Run the commands in order in Bash, stopping to resolve any errors.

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

### Ubuntu 22.04: development-package version conflicts

If installation reports that `libdrm-dev`, `libpulse-dev`, or `python3-dev` require older versions than the installed runtime packages, check that **`jammy-updates` is enabled**. Having only `jammy` and `jammy-security` can leave APT unable to find development packages matching libraries installed from the updates repository. Ubuntu publishes the matching Python packages in [jammy-updates](https://packages.ubuntu.com/jammy-updates/python3).

Inspect the sources and package candidates:

```bash
cat /etc/apt/sources.list
grep -R -E 'jammy|Suites:|Enabled:' /etc/apt/sources.list.d/ \
  --include='*.list' --include='*.sources'
apt-cache policy python3 python3-dev libdrm2 libdrm-dev libpulse0 libpulse-dev
```

For Ubuntu 22.04 on x86-64, if no active source includes `jammy-updates`, add it in a separate file and refresh the package index:

```bash
echo 'deb http://us.archive.ubuntu.com/ubuntu/ jammy-updates main restricted universe multiverse' \
  | sudo tee /etc/apt/sources.list.d/ubuntu-jammy-updates.list
sudo apt update
```

Only add this entry when missing; if an existing entry is disabled, re-enable that entry instead. These release-specific commands are for Ubuntu 22.04, not 24.04. Confirm that `apt update` now lists `jammy-updates`, then repeat the dependency installation command above. Refreshing the index does not itself upgrade installed packages.

Do not force runtime-library downgrades to satisfy the older development packages. The final APT message about “held broken packages” does not by itself identify an actual hold. If the conflict persists after restoring updates, inspect `apt-mark showhold` and `apt-cache policy` before changing anything else. Existing NVIDIA/CUDA package holds should not be removed wholesale to resolve these Ubuntu package mismatches.

## 3. Create a Python environment and download Zephyr

Use this project root as the west workspace. The downloaded checkout and dependencies are excluded from Git. In each new terminal, change into the project and source its environment helper:

```bash
cd /path/to/RTOS_Zephyr_Sensor_Project
source scripts/Zephyr_RTOS_Install.sh --env
```

Replace the example path with your actual project path. This mode sets `ZEPHYR_PROJECT_ROOT`, `ZEPHYR_BASE`, the local SDK path, and project-local cache and temporary directories. It activates `.venv` if it already exists. It does not change your shell startup files.

For initial setup:

```bash
python3 -m venv "$ZEPHYR_PROJECT_ROOT/.venv"
source "$ZEPHYR_PROJECT_ROOT/.venv/bin/activate"
python -m pip install --upgrade pip
python -m pip install west

west init -m https://github.com/zephyrproject-rtos/zephyr \
  --mr v4.2.0 "$ZEPHYR_PROJECT_ROOT"
cd "$ZEPHYR_PROJECT_ROOT"
west update
west packages pip --install
python -m pip install -r "$ZEPHYR_PROJECT_ROOT/requirements-esp32.txt"
python -m esptool version
```

`west` manages Zephyr's source workspace, builds, and flashing. `west update` downloads the module revisions selected by the release. `ZEPHYR_BASE` from the installer's environment function locates this checkout without writing a CMake package registration into your home directory.

The separate ESP32 requirements install `esptool` 4.8.1 and `pyserial` 3.5 into the project virtual environment. Zephyr's general Python requirements do not install the `esptool` package used by this guide's `python -m esptool` commands. The version check should print `4.8.1` without accessing the board.

Keep Python packages inside the virtual environment; do not use `sudo pip` or `sudo west`. Activate the environment again whenever you open a new terminal:

```bash
source /path/to/RTOS_Zephyr_Sensor_Project/scripts/Zephyr_RTOS_Install.sh --env
```

## 4. Install the SDK and Espressif binary dependencies

```bash
cd "$ZEPHYR_PROJECT_ROOT/zephyr"
"$ZEPHYR_PROJECT_ROOT/scripts/Zephyr_RTOS_Install.sh" --sdk-only
"$ZEPHYR_PROJECT_ROOT/scripts/Zephyr_RTOS_Install.sh" --fetch-blobs-only
```

The installer's SDK function downloads the official minimal SDK and ESP32 Xtensa toolchain, checks their SHA-256 checksums against the release checksum file, and installs them with host tools in `zephyr-sdk-0.17.2/` at the project root. Downloads and temporary files stay in `.cache/`. It does not register the SDK globally or reuse an SDK outside the project. The installer's environment function sets `ZEPHYR_SDK_INSTALL_DIR` explicitly. This follows the SDK's [setup options](https://github.com/zephyrproject-rtos/sdk-ng/blob/v0.17.2/scripts/template_setup_posix), omitting global CMake registration.

The Espressif HAL uses binary dependencies, including Wi-Fi and Bluetooth libraries. Fetch them after `west update`, as directed by the [ESP32 board prerequisites](https://github.com/zephyrproject-rtos/zephyr/blob/v4.2.0/boards/espressif/esp32_devkitc/doc/index.rst). A separate Arduino IDE or standalone ESP-IDF installation is not required for this workflow.

The installer retries blob downloads indefinitely, waiting 2, 4, 8, 16, then at most 30 seconds between attempts. West reuses files whose checksums match and downloads missing or incomplete files again; an incomplete individual file may restart rather than resume byte by byte. The installer proceeds to build and flash only after the fetch succeeds. Press **Ctrl+C** to cancel. Completed downloads are preserved for the next run. To fetch only the blobs, run `./scripts/Zephyr_RTOS_Install.sh --fetch-blobs-only` from the project root. Other setup stages still stop on errors.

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

**Log out of the Ubuntu desktop session and log back in** to apply the new membership. Then open a terminal, source the installer with `--env` using your actual project path, and select the port found above:

```bash
groups
source /path/to/RTOS_Zephyr_Sensor_Project/scripts/Zephyr_RTOS_Install.sh --env
cd "$ZEPHYR_PROJECT_ROOT/zephyr"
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
cd "$ZEPHYR_PROJECT_ROOT/zephyr"
west build -p always -d "$ZEPHYR_PROJECT_ROOT/build/esp32-hello" \
  -b esp32_devkitc/esp32/procpu --no-sysbuild samples/hello_world \
  -- -DCONFIG_ESP_SPIRAM=n
```

Here, `procpu` selects the primary CPU, `-p always` recreates this build directory, and `CONFIG_ESP_SPIRAM=n` explicitly disables external RAM. `--no-sysbuild` selects the board's default simple-boot workflow. This produces a standalone Zephyr application image; MCUboot is a separate setup if bootloader features are needed later.

The expected output files include:

```text
$ZEPHYR_PROJECT_ROOT/build/esp32-hello/zephyr/zephyr.elf
$ZEPHYR_PROJECT_ROOT/build/esp32-hello/zephyr/zephyr.bin
```

Wait for the build to finish successfully before flashing. The [v4.2.0 board definition](https://github.com/zephyrproject-rtos/zephyr/blob/v4.2.0/boards/espressif/esp32_devkitc/esp32_devkitc_procpu.dts) defines UART0 at 115200 baud and the hardware defaults used here.

## 7. Flash Zephyr onto the ESP32

Flashing replaces the existing application on the board. Close any serial monitor first so it does not hold the port open.

```bash
cd "$ZEPHYR_PROJECT_ROOT/zephyr"
west flash -d "$ZEPHYR_PROJECT_ROOT/build/esp32-hello" --runner esp32 \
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
source /path/to/RTOS_Zephyr_Sensor_Project/scripts/Zephyr_RTOS_Install.sh --env
cd "$ZEPHYR_PROJECT_ROOT/zephyr"
export ESP32_PORT=/dev/ttyUSB0

west build -d "$ZEPHYR_PROJECT_ROOT/build/esp32-hello"
west flash -d "$ZEPHYR_PROJECT_ROOT/build/esp32-hello" --runner esp32 \
  --esp-device "$ESP32_PORT" --esp-baud-rate 115200
picocom --baud 115200 --flow n "$ESP32_PORT"
```

Use the full pristine-build command in step 6 when changing the board or initial configuration. You do not need to repeat `west init`. After intentionally updating workspace modules with `west update`, repeat `west packages pip --install` and `west blobs fetch hal_espressif` before rebuilding. Keep the Zephyr release pinned unless you intend to migrate the project.

## 10. Troubleshooting

| Symptom | What to check |
| --- | --- |
| `west: command not found` | Activate `"$ZEPHYR_PROJECT_ROOT/.venv"`; check `python -m pip show west`. |
| `externally-managed-environment` from pip | Use the virtual environment in step 3 rather than Ubuntu's system Python. |
| `No module named esptool` | Source `scripts/Zephyr_RTOS_Install.sh --env`, then run `python -m pip install -r "$ZEPHYR_PROJECT_ROOT/requirements-esp32.txt"`. Verify with `python -m esptool version`. |
| Unknown west command such as `build` or `sdk` | Change into `"$ZEPHYR_PROJECT_ROOT/zephyr"`; confirm `west update` and Python dependency installation completed. |
| No `/dev/ttyUSB*` device | Try another data cable or USB port; inspect `lsusb` and `sudo dmesg`. If the driver is missing from the loaded modules, try `sudo modprobe cp210x`, then reconnect. For a VM, pass the USB device through to Ubuntu. |
| `Permission denied` opening the serial port | Confirm active `dialout` membership after logging out and back in. Check permissions on the selected port. |
| Port busy or intermittent connection | Close picocom, Arduino serial monitors, and other terminals. `fuser "$ESP32_PORT"` can identify a process using the device. |
| Upload timeout or failed packet transfer | Use BOOT/EN as described above; retain 115200 upload baud, use a reliable cable, and remove external wiring. |
| SDK or Xtensa compiler not found | Source `scripts/Zephyr_RTOS_Install.sh --env` from the project root and repeat step 4. Confirm `ZEPHYR_SDK_INSTALL_DIR` points inside this project. |
| Missing Espressif libraries/blobs | Run `west blobs fetch hal_espressif` inside the workspace, then rebuild. |
| `Connection reset by peer` while fetching blobs | Run `./scripts/Zephyr_RTOS_Install.sh --fetch-blobs-only` from the project root to resume with retries. If failures persist, check network/proxy connectivity and the reported download URL. |
| PSRAM initialization error | Rebuild using step 6, which explicitly disables external RAM for this WROOM board. |
| No Hello World output | Verify the selected port and 115200 console baud; press EN with BOOT released after opening the terminal. Check the complete boot log if it keeps resetting. |
| Brownout or repeated resets | Check USB power and the cable; test with external peripherals disconnected. |
| Blinky fails with an `led0` error | Use Hello World first. A later Blinky application needs a real LED connection and a matching device-tree alias. |

Once Hello World runs, the next step is to create the sensor application and describe its actual wiring in a device-tree overlay. Keep the Inland pinout as the hardware reference when adapting the generic board target.

These instructions were checked against the linked release sources. Building and flashing on the physical Inland board remain the final validation steps.

