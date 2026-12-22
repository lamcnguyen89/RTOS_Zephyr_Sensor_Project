#!/usr/bin/env bash
# Ubuntu host setup and ESP-WROOM-32 Hello World installation.
# See ../Documentation/Installing_Zephyr_RTOS_ESP32.md.
set -Eeuo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
SUPPORT="$SCRIPT_DIR/zephyr_install_support.py"
WORKSPACE="$(cd -- "$SCRIPT_DIR/.." && pwd -P)"
PORT="${ESP32_PORT:-}"
VERIFY_TIMEOUT=45
BUILD_ONLY=0
SKIP_PACKAGES=0
STAGE=arguments
LOG_FILE=

usage() {
    cat <<'EOF'
Usage: ./scripts/Zephyr_RTOS_Install.sh [options]

Installs Ubuntu dependencies, Zephyr v4.2.0, SDK 0.17.2 and Espressif
blobs; builds, flashes and verifies Hello World on a 4 MiB ESP32.
Run as your normal user, not with sudo. System setup uses sudo as needed.
Flashing replaces the board's existing application.

Options:
  --port DEVICE           Serial device (or set ESP32_PORT). Otherwise select
                          the only connected Silicon Labs CP210x adapter.
  --timeout SECONDS       Serial verification timeout, 1-600 (default: 45).
  --skip-system-packages  Skip APT setup and dialout membership changes.
  --build-only            Install tools and build; do not access/flash a board.
  -h, --help              Show this help without changing anything.

Close other serial monitors and connect the ESP32 with a USB data cable.
If dialout membership is newly added, a logout/login may be needed before
flashing. Rerun this script afterward; it reuses the pinned workspace/SDK.
Zephyr, modules, .venv, SDK, caches, builds and logs stay in the project
containing this script, regardless of the directory you run it from.
Logs are saved under PROJECT_ROOT/install-logs/.
EOF
}

die() { printf '\nERROR: %s\n' "$*" >&2; exit 1; }
stage() { STAGE="$1"; printf '\n== %s ==\n' "$STAGE"; }
failed() {
    local status=$?
    printf '\nFailed during %s (exit %s).\n' "$STAGE" "$status" >&2
    [[ -z "$LOG_FILE" ]] || printf 'Log: %s\n' "$LOG_FILE" >&2
    exit "$status"
}
trap failed ERR

while (($#)); do
    case "$1" in
        --port|--timeout)
            (($# >= 2)) && [[ -n "$2" && "$2" != --* ]] || die "$1 requires a value."
            case "$1" in
                --port) PORT="$2" ;;
                --timeout) VERIFY_TIMEOUT="$2" ;;
            esac
            shift 2 ;;
        --skip-system-packages) SKIP_PACKAGES=1; shift ;;
        --build-only) BUILD_ONLY=1; shift ;;
        -h|--help) usage; exit 0 ;;
        *) die "Unknown option: $1 (use --help)." ;;
    esac
done

[[ "$VERIFY_TIMEOUT" =~ ^[1-9][0-9]{0,2}$ ]] && ((VERIFY_TIMEOUT <= 600)) \
    || die '--timeout must be an integer from 1 to 600.'
((EUID != 0)) || die 'Run as your normal user; do not prefix this script with sudo.'
[[ -r /etc/os-release ]] || die 'This installer requires Ubuntu 22.04 or 24.04.'
# shellcheck disable=SC1091
source /etc/os-release
[[ "$ID" == ubuntu && ( "$VERSION_ID" == 22.04 || "$VERSION_ID" == 24.04 ) ]] \
    || die 'Supported hosts: Ubuntu 22.04 and 24.04.'
HOST_ARCH="$(dpkg --print-architecture)"
[[ "$HOST_ARCH" == amd64 || "$HOST_ARCH" == arm64 ]] || die "Unsupported host architecture: $HOST_ARCH"
command -v python3 >/dev/null || die 'Install python3 first: sudo apt install python3'
[[ -f "$SUPPORT" ]] || die "Missing helper: $SUPPORT. Keep it beside this script."
WORKSPACE="$(realpath -m -- "$WORKSPACE")"
[[ "$WORKSPACE" != / && "$WORKSPACE" != "$HOME" && ! "$WORKSPACE" =~ [[:space:]] ]] \
    || die 'The project must be in a dedicated directory without whitespace.'
# shellcheck source=zephyr_env.sh
source "$SCRIPT_DIR/zephyr_env.sh"
mkdir -p "$WORKSPACE/install-logs"
LOG_FILE="$(mktemp "$WORKSPACE/install-logs/install-XXXXXXXX.log")"
exec > >(tee -a "$LOG_FILE") 2>&1
printf 'Workspace: %s\nLog: %s\n' "$WORKSPACE" "$LOG_FILE"

if (( ! SKIP_PACKAGES )); then
    stage 'Ubuntu packages'
    sudo -v
    # Parse both traditional .list files and deb822 .sources files.
    UPDATE_COMPONENTS="$(python3 "$SUPPORT" apt-components "$VERSION_CODENAME-updates")"
    if [[ -z "$UPDATE_COMPONENTS" ]]; then
        if [[ "$HOST_ARCH" == amd64 ]]; then
            MIRROR=http://us.archive.ubuntu.com/ubuntu/
        else
            MIRROR=http://ports.ubuntu.com/ubuntu-ports/
        fi
        SOURCE_FILE="/etc/apt/sources.list.d/zephyr-${VERSION_CODENAME}-updates.list"
        [[ ! -e "$SOURCE_FILE" ]] || die "Inspect $SOURCE_FILE: it exists but provides no active updates source."
        printf 'Adding missing %s-updates repository.\n' "$VERSION_CODENAME"
        printf 'deb %s %s-updates main restricted universe multiverse\n' "$MIRROR" "$VERSION_CODENAME" \
            | sudo tee "$SOURCE_FILE" >/dev/null
    elif [[ " $UPDATE_COMPONENTS " != *' main '* || " $UPDATE_COMPONENTS " != *' universe '* ]]; then
        die "Enable main and universe in your existing ${VERSION_CODENAME}-updates source, then rerun."
    fi
    sudo apt-get update
    PACKAGES=(git cmake ninja-build gperf ccache dfu-util device-tree-compiler
        wget python3-dev python3-venv python3-tk xz-utils file make gcc g++
        libsdl2-dev libmagic1 usbutils picocom ca-certificates)
    if [[ "$HOST_ARCH" == amd64 ]]; then
        PACKAGES+=(gcc-multilib g++-multilib)
    fi
    # --no-remove stops resolution that would remove installed packages.
    sudo apt-get install -y --no-remove --no-install-recommends "${PACKAGES[@]}"
    if ! id -nG "$(id -un)" | tr ' ' '\n' | grep -qx dialout; then
        sudo usermod -aG dialout "$(id -un)"
        printf 'Added dialout membership; logout/login may be needed before serial access.\n'
    fi
fi

stage 'Host tool versions'
python3 -c 'import sys; assert sys.version_info >= (3, 10), "Python 3.10+ required"'
CMAKE_VERSION="$(cmake --version | head -n 1 | awk '{print $3}')"
DTC_VERSION="$(dtc --version | awk '{print $NF}')"
dpkg --compare-versions "$CMAKE_VERSION" ge 3.20.5 || die 'CMake 3.20.5+ required.'
dpkg --compare-versions "$DTC_VERSION" ge 1.4.6 || die 'Devicetree compiler 1.4.6+ required.'

stage 'Python virtual environment and Zephyr workspace'
if [[ ! -d "$WORKSPACE/.venv" ]]; then
    python3 -m venv "$WORKSPACE/.venv"
fi
[[ -x "$WORKSPACE/.venv/bin/python" ]] || die 'Existing project .venv is incomplete; repair it before retrying.'
# shellcheck disable=SC1091
source "$WORKSPACE/.venv/bin/activate"
python -m pip install --upgrade pip
python -m pip install west
if [[ ! -d "$WORKSPACE/.west" ]]; then
    [[ ! -e "$WORKSPACE/zephyr" ]] || die 'Found zephyr without .west; repair the project west workspace before retrying.'
    west init -m https://github.com/zephyrproject-rtos/zephyr --mr v4.2.0 "$WORKSPACE"
fi
cd "$WORKSPACE"
[[ "$(west config manifest.path)" == zephyr ]] || die 'Existing workspace uses a different manifest path.'
[[ "$(git -C zephyr rev-parse HEAD)" == "$(git -C zephyr rev-parse 'v4.2.0^{commit}')" ]] \
    || die 'Existing project Zephyr checkout is not v4.2.0. No checkout was overwritten.'
[[ -z "$(git -C zephyr status --porcelain --untracked-files=no)" ]] \
    || die 'Existing Zephyr checkout has tracked changes; save them before retrying.'
west update
# ZEPHYR_BASE locates this checkout without writing ~/.cmake/package entries.
west packages pip --install
stage 'ESP32 flashing and serial dependencies'
python -m pip install -r "$SCRIPT_DIR/requirements-esp32.txt"
python -c 'import serial, esptool'
python -m esptool version

stage 'Zephyr SDK'
cd "$WORKSPACE/zephyr"
"$SCRIPT_DIR/install_zephyr_sdk.sh"
stage 'Espressif binary blob downloads'
"$SCRIPT_DIR/fetch_zephyr_blobs.sh"

stage 'Build ESP32 Hello World'
BUILD_DIR="$WORKSPACE/build/esp32-hello"
west build -p always -d "$BUILD_DIR" -b esp32_devkitc/esp32/procpu \
    --no-sysbuild samples/hello_world -- -DCONFIG_ESP_SPIRAM=n
[[ -s "$BUILD_DIR/zephyr/zephyr.bin" ]] || die 'Build did not produce zephyr.bin.'
if ((BUILD_ONLY)); then
    printf '\nBuild complete: %s\nBoard has not been flashed or verified.\n' "$BUILD_DIR/zephyr/zephyr.bin"
    exit 0
fi

stage 'Identify ESP32 and check flash capacity'
if [[ -z "$PORT" ]]; then
    PORT="$(python "$SUPPORT" detect-port)"
fi
[[ -c "$PORT" ]] || die "Serial device not found: $PORT. Connect the board or use --port DEVICE."
[[ -r "$PORT" && -w "$PORT" ]] \
    || die "Cannot access $PORT. Log out/login to activate dialout membership, then rerun (optionally --skip-system-packages)."
printf 'Using %s. Close other serial monitors.\n' "$PORT"
printf 'If Connecting stalls: hold BOOT, tap EN/RESET, then release BOOT when transfer begins.\n'
FLASH_INFO="$WORKSPACE/install-logs/flash-id-$(basename "$LOG_FILE")"
python -m esptool --chip esp32 --port "$PORT" --baud 115200 flash_id 2>&1 | tee "$FLASH_INFO"
grep -Eiq 'Detected flash size: *4[[:space:]]*MB([[:space:]]|$)' "$FLASH_INFO" \
    || die 'Could not confirm 4 MiB flash. Resolve flash size/partitions before flashing this target.'

stage 'Flash ESP32 (replaces existing application)'
west flash -d "$BUILD_DIR" --runner esp32 --esp-device "$PORT" --esp-baud-rate 115200

stage 'Verify Hello World over serial'
printf 'Release BOOT. If automatic reset fails, press EN/RESET during the next %s seconds.\n' "$VERIFY_TIMEOUT"
SERIAL_LOG="$WORKSPACE/install-logs/serial-$(basename "$LOG_FILE")"
python "$SUPPORT" verify "$PORT" "$VERIFY_TIMEOUT" "$SERIAL_LOG"
printf '\nSUCCESS: Zephyr Hello World received from %s.\nSerial log: %s\n' "$PORT" "$SERIAL_LOG"
