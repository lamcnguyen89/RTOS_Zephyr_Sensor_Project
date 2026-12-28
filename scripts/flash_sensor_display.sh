#!/usr/bin/env bash
# Build and upload this project's sensor display firmware from an existing
# workspace. The installer is separate. This script sets up its own process
# environment and uses tools already present in the project folders.

# Stop if a command fails, a variable is unset, or any command in a pipeline fails.
set -euo pipefail

usage() {
    cat <<'EOF'
Usage: flash_sensor_display.sh [--wifi | --usb-only] [--port DEVICE | --build-only]

Build and flash the ESP32 sensor display app with USB, Wi-Fi and Bluetooth LE
by default. Connect the board over USB and close other serial monitors.

  --port DEVICE   Use this serial device (otherwise use ESP32_PORT or detect
                  the only connected Silicon Labs CP2102 adapter).
  --wifi          Include the standalone Wi-Fi dashboard and BLE (default).
  --usb-only      Build the USB dashboard by itself.
  --build-only    Build without opening a serial port or flashing the board.
  -h, --help      Show this help.
EOF
}

die() {
    printf 'Error: %s\n' "$*" >&2
    exit 1
}

# Start with the environment's port (if set), then allow --port to override it.
# Parse flags before setting up the build or trying to open a device.
port="${ESP32_PORT:-}"
build_only=false
wifi=true
while (($#)); do
    case "$1" in
        --port)
            (($# >= 2)) && [[ -n "$2" && "$2" != -* ]] || die '--port requires a serial device.'
            port="$2"
            shift 2
            ;;
        --wifi) wifi=true; shift ;;
        --usb-only) wifi=false; shift ;;
        --build-only) build_only=true; shift ;;
        -h|--help) usage; exit 0 ;;
        *) die "Unknown option: $1. See --help." ;;
    esac
done

# Resolve the project location from this file, so the script also works when
# launched from a different directory. Use a dedicated build directory for app/.
project_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd -P)"
build_dir="$project_root/build/sensor-display"
build_args=()
# USB is in the base app. The default build layers the hotspot and BLE configs on top.
if [[ "$wifi" == true ]]; then
    build_dir="$project_root/build/sensor-display-wifi"
    wifi_conf="$project_root/app/wifi.conf"
    [[ -f "$wifi_conf" ]] ||
        die 'Missing app/wifi.conf. Run ./scripts/Zephyr_RTOS_Install.sh --wifi-config-only.'
    build_args=(-- "-DEXTRA_CONF_FILE=$wifi_conf;$project_root/app/ble.conf")
fi
export ZEPHYR_BASE="$project_root/zephyr"
export ZEPHYR_TOOLCHAIN_VARIANT=zephyr
export ZEPHYR_SDK_INSTALL_DIR="$project_root/zephyr-sdk-0.17.2"
export XDG_CACHE_HOME="$project_root/.cache"

# Put the project's Python and west executables first on PATH. These exports
# apply to this script and its children, without changing the calling shell.
export PYTHONNOUSERSITE=1
export PATH="$project_root/.venv/bin:$PATH"

# Give a setup hint if the expected workspace, west, or SDK is missing.
[[ -f "$project_root/.west/config" && -f "$ZEPHYR_BASE/west.yml" \
    && -x "$project_root/.venv/bin/west" && -d "$ZEPHYR_SDK_INSTALL_DIR" ]] \
    || die 'Zephyr tools are missing. See Documentation/Installing_Zephyr_RTOS_ESP32.md.'
cd -- "$project_root"

# In a flash run, check the port before spending time on a build. A build-only
# run can run with the board unplugged and bypasses all serial operations.
if [[ "$build_only" == false ]]; then
    if [[ -z "$port" ]]; then
        port="$(python - <<'PY'
from serial.tools.list_ports import comports

ports = comports()
# Match the USB vendor and product IDs of the board's CP2102 serial bridge.
# Print only the device path on stdout since Bash captures it into port.
matches = [port.device for port in ports if (port.vid, port.pid) == (0x10C4, 0xEA60)]
if len(matches) != 1:
    available = ', '.join(port.device for port in ports) or 'none'
    raise SystemExit(f'Expected one CP2102 adapter, found {len(matches)}. '
                     f'Available ports: {available}. Use --port DEVICE.')
print(matches[0])
PY
)" || die 'Could not select the ESP32 serial port.'
    fi
    # Test for a character device and read/write permission. The actual
    # chip and flash capacity are checked over the port after building.
    [[ -c "$port" ]] || die "Serial device not found: $port. Connect the ESP32 or use --port DEVICE."
    [[ -r "$port" && -w "$port" ]] || die "Cannot access $port. Check your dialout group membership."
fi

# Build the sensor application for the ESP32 primary CPU. The build directory
# is reused, so west normally rebuilds only what a source change requires.
# --no-sysbuild builds a standalone Zephyr image using the board's simple boot.
west build -b esp32_devkitc/esp32/procpu --no-sysbuild -d "$build_dir" app "${build_args[@]}"
[[ -s "$build_dir/zephyr/zephyr.bin" ]] || die 'The build did not produce zephyr.bin.'
if [[ "$build_only" == true ]]; then
    printf 'Firmware built at %s\n' "$build_dir/zephyr/zephyr.bin"
    exit 0
fi

printf 'Checking the ESP32 on %s. If connection stalls, hold BOOT and tap EN/RESET.\n' "$port"
# Ask the bootloader to identify the device. Capture both output streams so
# errors can be shown and the script can check for the expected 4 MiB flash.
# LC_ALL=C keeps the command output in the locale the pattern expects.
if ! flash_info="$(LC_ALL=C python -m esptool --chip esp32 --port "$port" --baud 115200 flash_id 2>&1)"; then
    printf '%s\n' "$flash_info" >&2
    die "Could not connect to the ESP32 on $port. Close other serial monitors and retry."
fi
printf '%s\n' "$flash_info"
[[ "$flash_info" =~ Detected[[:space:]]flash[[:space:]]size:[[:space:]]+4[[:space:]]*MB([[:space:]]|$) ]] \
    || die 'This firmware targets a 4 MiB ESP32. The detected flash size does not match.'

# The west runner uses the flash offset and settings from this build. It exits
# nonzero on upload failure, so the success message appears only after it returns.
# Use a serial monitor afterward to check that the new application is running.
west flash -d "$build_dir" --runner esp32 --esp-device "$port" --esp-baud-rate 115200
printf 'Sensor display firmware flashed on %s.\n' "$port"
