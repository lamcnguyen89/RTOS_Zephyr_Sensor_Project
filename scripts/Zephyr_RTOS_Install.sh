#!/usr/bin/env bash
# Ubuntu host setup and ESP-WROOM-32 Hello World installation.
# See ../Documentation/Installing_Zephyr_RTOS_ESP32.md.
# When run directly, this script prepares the host and tests the toolchain
# with Zephyr's Hello World sample. Use flash_sensor_display.sh to build and
# upload the project's sensor application after setup.

# Export paths for Zephyr, the compiler, and Python tools. BASH_SOURCE points
# at this script even when it is sourced from a shell in another directory.
setup_environment() {
    ZEPHYR_PROJECT_ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd -P)"
    export ZEPHYR_PROJECT_ROOT
    export ZEPHYR_BASE="$ZEPHYR_PROJECT_ROOT/zephyr"
    export ZEPHYR_TOOLCHAIN_VARIANT=zephyr
    export ZEPHYR_SDK_INSTALL_DIR="$ZEPHYR_PROJECT_ROOT/zephyr-sdk-0.17.2"

    # Keep caches, temp files, and west's global configuration for this run
    # with the workspace. Ignore packages from the user's Python site directory.
    export XDG_CACHE_HOME="$ZEPHYR_PROJECT_ROOT/.cache"
    export PIP_CACHE_DIR="$XDG_CACHE_HOME/pip"
    export CCACHE_DIR="$XDG_CACHE_HOME/ccache"
    export TMPDIR="$XDG_CACHE_HOME/tmp"
    export WEST_CONFIG_GLOBAL="$XDG_CACHE_HOME/westconfig"
    export PYTHONNOUSERSITE=1
    mkdir -p "$TMPDIR" "$PIP_CACHE_DIR" "$CCACHE_DIR"

    # On the first run .venv may not exist yet. The installer creates and
    # activates it later. On a prepared workspace, activation selects its tools.
    if [[ -f "$ZEPHYR_PROJECT_ROOT/.venv/bin/activate" ]]; then
        # shellcheck disable=SC1091
        source "$ZEPHYR_PROJECT_ROOT/.venv/bin/activate"
    fi
}

# When sourced with --env, return immediately after setting up the caller's
# shell. This is useful for running west manually from that shell afterward.
if [[ "${BASH_SOURCE[0]}" != "$0" ]]; then
    if [[ $# == 1 && "$1" == --env ]]; then
        setup_environment
        return
    fi
    printf 'Use: source scripts/Zephyr_RTOS_Install.sh --env\n' >&2
    return 2
fi

# Direct execution uses strict shell options. A failed command, an unset
# variable, or a failed stage of a pipeline can stop the install. -E lets
# the ERR trap below run in functions and subshells as well.
set -Eeuo pipefail

# Run the inline Python helper with a subcommand and its arguments. The quoted
# heredoc delimiter keeps Bash from expanding any of the Python source.
python_support() {
    python3 - "$@" <<'PYTHON_SUPPORT'
#!/usr/bin/env python3
"""APT source inspection and serial verification for Zephyr_RTOS_Install.sh."""

import argparse
from pathlib import Path
import re
import shlex
import sys
import time


def apt_components(suite, root=Path('/etc/apt')):
    """Return components from enabled binary sources, in either APT format."""
    # APT reads the main sources.list as well as files under sources.list.d.
    # This scan lets the Bash installer decide whether an update source exists.
    components = set()
    files = [root / 'sources.list', *sorted((root / 'sources.list.d').glob('*.list')),
             *sorted((root / 'sources.list.d').glob('*.sources'))]
    for path in files:
        if not path.is_file():
            continue
        text = path.read_text()
        if path.suffix != '.sources':
            # Traditional lines contain a type, optional brackets, a URL,
            # a suite, and components. Only binary packages for this suite count.
            for line in text.splitlines():
                line = line.split('#', 1)[0].strip()
                line = re.sub(r'^deb\s+\[[^]]*\]\s+', 'deb ', line)
                fields = shlex.split(line)
                if len(fields) >= 4 and fields[0] == 'deb' and fields[2] == suite:
                    components.update(fields[3:])
            continue
        # deb822 fields can continue on indented lines; comments are ignored.
        # The extra empty line processes the final stanza even at end of file.
        fields = {}
        key = None
        for line in [*text.splitlines(), '']:
            if line.lstrip().startswith('#'):
                continue
            if not line.strip():
                if (fields.get('enabled', 'yes').lower() != 'no'
                        and 'deb' in fields.get('types', '').split()
                        and suite in fields.get('suites', '').split()):
                    components.update(fields.get('components', '').split())
                fields, key = {}, None
            elif line[0].isspace() and key:
                fields[key] += ' ' + line.strip()
            elif ':' in line:
                key, value = line.split(':', 1)
                key = key.lower()
                fields[key] = value.strip()
    return sorted(components)


def select_port(ports):
    # Silicon Labs CP2102/CP210x USB UART as specified for the Inland board.
    # Require a unique match so the installer does not guess between boards.
    matches = [p.device for p in ports if p.vid == 0x10C4 and p.pid == 0xEA60]
    if len(matches) != 1:
        available = ', '.join(p.device for p in ports) or 'none'
        raise RuntimeError(f'Expected one CP210x adapter, found {len(matches)}. '
                           f'Available ports: {available}. Use --port DEVICE.')
    return matches[0]


def verify(port, timeout, log_path):
    import serial

    # DTR and RTS are modem-control lines wired through the board's reset
    # circuit. Open with GPIO0 released, then pulse EN to boot the application.
    connection = serial.Serial(port=None, baudrate=115200, timeout=0.2,
                               xonxoff=False, rtscts=False, dsrdtr=False,
                               exclusive=True)
    connection.dtr = False
    connection.rts = False
    connection.port = port
    with connection:
        connection.rts = True
        time.sleep(0.1)
        # Drop buffered output from before the reset before letting the chip boot.
        connection.reset_input_buffer()
        connection.rts = False
        deadline = time.monotonic() + timeout
        captured = b''
        with Path(log_path).open('wb') as output:
            # Keep the full serial capture on disk and a rolling window in
            # memory. A boot marker can arrive across more than one read.
            while time.monotonic() < deadline:
                chunk = connection.read(1024)
                if not chunk:
                    continue
                output.write(chunk)
                output.flush()
                print(chunk.decode('utf-8', errors='replace'), end='', flush=True)
                captured = (captured + chunk)[-65536:]
                if (b'Booting Zephyr OS' in captured
                        and b'Hello World! esp32_devkitc' in captured):
                    return
    raise RuntimeError(f'No Zephyr boot banner and ESP32 Hello World within {timeout}s. '
                       f'Press EN/RESET with BOOT released on retry. Serial log: {log_path}')


def main():
    # Bash calls one of three subcommands. Return nonzero so the caller can
    # stop if port detection, a serial operation, or boot verification fails.
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest='command', required=True)
    sub.add_parser('apt-components').add_argument('suite')
    sub.add_parser('detect-port')
    monitor = sub.add_parser('verify')
    monitor.add_argument('port')
    monitor.add_argument('timeout', type=int)
    monitor.add_argument('log_path')
    args = parser.parse_args()
    try:
        if args.command == 'apt-components':
            print(' '.join(apt_components(args.suite)))
        elif args.command == 'detect-port':
            from serial.tools import list_ports
            print(select_port(list(list_ports.comports())))
        else:
            verify(args.port, args.timeout, args.log_path)
    except (OSError, RuntimeError) as exc:
        print(f'ERROR: {exc}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
PYTHON_SUPPORT
}

# Parentheses run the function body in a subshell so its variables, working
# directory, and exit calls stay local to the SDK operation.
install_sdk() (
SDK_VERSION=0.17.2
TOOLCHAIN=xtensa-espressif_esp32_zephyr-elf
# Pick an SDK archive that runs on the Ubuntu host. TOOLCHAIN is the compiler
# for the target ESP32 and is the same on both supported host architectures.
case "$(uname -m)" in
    x86_64) SDK_HOST=linux-x86_64 ;;
    aarch64) SDK_HOST=linux-aarch64 ;;
    *) printf 'Unsupported SDK host architecture.\n' >&2; exit 1 ;;
esac
SDK_DIR="$ZEPHYR_SDK_INSTALL_DIR"
DOWNLOADS="$XDG_CACHE_HOME/sdk-downloads"
RELEASE="https://github.com/zephyrproject-rtos/sdk-ng/releases/download/v$SDK_VERSION"
COMPILER="$SDK_DIR/$TOOLCHAIN/bin/$TOOLCHAIN-gcc"
# Reuse the SDK only if a previous setup finished and the matching compiler
# and version file are present. The marker is written at the end of this function.
if [[ -f "$SDK_DIR/.project-setup-complete" && -x "$COMPILER" \
      && -f "$SDK_DIR/sdk_version" && "$(cat "$SDK_DIR/sdk_version")" == "$SDK_VERSION" ]]; then
    printf 'Using project SDK: %s\n' "$SDK_DIR"
    exit 0
fi
mkdir -p "$DOWNLOADS"
# Download the release's checksums before fetching the archives. The .part
# suffix keeps unfinished downloads separate from completed cache files.
wget --no-hsts -q --show-progress -O "$DOWNLOADS/sha256.sum.part" "$RELEASE/sha256.sum"
mv "$DOWNLOADS/sha256.sum.part" "$DOWNLOADS/sha256.sum"

download_verified() {
    local filename="$1" checksum
    # Look up the archive in the checksum manifest. Both standard sha256sum
    # filenames and names prefixed with * are accepted by this lookup.
    checksum="$(awk -v name="$filename" '$2 == name || $2 == "*" name {print $1}' "$DOWNLOADS/sha256.sum")"
    [[ "$checksum" =~ ^[[:xdigit:]]{64}$ ]] || { printf 'Missing SDK checksum: %s\n' "$filename" >&2; return 1; }
    # Reuse a cached archive if it matches. Verify new downloads before
    # renaming them so extraction only sees complete, checked files.
    if [[ ! -f "$DOWNLOADS/$filename" ]] || \
        ! (cd "$DOWNLOADS" && printf '%s  %s\n' "$checksum" "$filename" | sha256sum --check --status); then
        wget --no-hsts -q --show-progress -O "$DOWNLOADS/$filename.part" "$RELEASE/$filename"
        (cd "$DOWNLOADS" && printf '%s  %s.part\n' "$checksum" "$filename" | sha256sum --check)
        mv "$DOWNLOADS/$filename.part" "$DOWNLOADS/$filename"
    fi
}

SDK_ARCHIVE="zephyr-sdk-${SDK_VERSION}_${SDK_HOST}_minimal.tar.xz"
TOOLCHAIN_ARCHIVE="toolchain_${SDK_HOST}_${TOOLCHAIN}.tar.xz"
# Combine the minimal SDK with just the compiler needed by this project.
download_verified "$SDK_ARCHIVE"
download_verified "$TOOLCHAIN_ARCHIVE"
tar -xf "$DOWNLOADS/$SDK_ARCHIVE" -C "$ZEPHYR_PROJECT_ROOT"
tar -xf "$DOWNLOADS/$TOOLCHAIN_ARCHIVE" -C "$SDK_DIR"
# -h installs host tools in the SDK directory; omit -c (global registration).
"$SDK_DIR/setup.sh" -t "$TOOLCHAIN" -h
[[ -x "$COMPILER" && "$(cat "$SDK_DIR/sdk_version")" == "$SDK_VERSION" ]]
touch "$SDK_DIR/.project-setup-complete"
)

fetch_blobs() (
    # Blob downloads are separate from git checkouts. west verifies and
    # reuses files across attempts, so retrying does not restart every download.
    trap 'exit 130' INT
    trap 'exit 143' TERM
    cd "$ZEPHYR_BASE"
    local attempt=1 delay=2 status
    printf 'Blob downloads retry until complete. Press Ctrl+C to stop.\n'
    while true; do
        printf '\nFetching Espressif blobs (attempt %s). Verified files are reused.\n' "$attempt"
        if west blobs fetch hal_espressif; then
            return 0
        else
            status=$?
        fi
        # Do not turn explicit cancellation into another download attempt.
        if ((status == 130 || status == 143)); then
            return "$status"
        fi
        printf 'Blob fetch exited %s; retrying in %s seconds (Ctrl+C to stop).\n' \
            "$status" "$delay" >&2
        sleep "$delay"
        attempt=$((attempt + 1))
        # Double the wait after a failure, up to 30 seconds between attempts.
        if ((delay < 30)); then
            delay=$((delay * 2))
            if ((delay > 30)); then delay=30; fi
        fi
    done
)


# Locate the workspace from the script path, then set defaults before parsing
# options. A later --port takes precedence over ESP32_PORT.
SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
WORKSPACE="$(cd -- "$SCRIPT_DIR/.." && pwd -P)"
PORT="${ESP32_PORT:-}"
VERIFY_TIMEOUT=45
BUILD_ONLY=0
SKIP_PACKAGES=0
DOWNLOAD_MODE=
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
  --fetch-blobs-only      Retry blob downloads only; requires a prepared workspace.
  --sdk-only              Install/reuse the project SDK only.
  --wifi-config-only      Create or update the private hotspot config only.
  --env                   When sourced, prepare the development environment only.
  -h, --help              Show this help without changing anything.

Close other serial monitors and connect the ESP32 with a USB data cable.
If dialout membership is newly added, a logout/login may be needed before
flashing. Rerun this script afterward; it reuses the pinned workspace/SDK.
Zephyr, modules, .venv, SDK, caches, builds and logs stay in the project
containing this script, regardless of the directory you run it from.
Blob downloads retry indefinitely with a maximum 30-second wait. Ctrl+C stops.
Logs are saved under PROJECT_ROOT/install-logs/.
EOF
}

die() { printf '\nERROR: %s\n' "$*" >&2; exit 1; }
stage() { STAGE="$1"; printf '\n== %s ==\n' "$STAGE"; }
failed() {
    # Save the original failure status before printing the active stage and log path.
    local status=$?
    printf '\nFailed during %s (exit %s).\n' "$STAGE" "$status" >&2
    [[ -z "$LOG_FILE" ]] || printf 'Log: %s\n' "$LOG_FILE" >&2
    exit "$status"
}
trap failed ERR
trap 'exit 130' INT
trap 'exit 143' TERM

# Consume an option and its value together, or a standalone flag on its own.
# --help exits here before the environment, APT, or USB are touched.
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
        --fetch-blobs-only|--sdk-only|--wifi-config-only)
            [[ -z "$DOWNLOAD_MODE" ]] || die 'Choose only one download-only mode.'
            DOWNLOAD_MODE="$1"; shift ;;
        --env) die 'Use: source scripts/Zephyr_RTOS_Install.sh --env' ;;
        --build-only) BUILD_ONLY=1; shift ;;
        -h|--help) usage; exit 0 ;;
        *) die "Unknown option: $1 (use --help)." ;;
    esac
done

configure_wifi() (
    local target="$WORKSPACE/app/wifi.conf"
    local source="$WORKSPACE/app/wifi.conf.example"
    local password='' temp
    local LC_ALL=C

    if [[ -f "$target" ]]; then
        if [[ "$DOWNLOAD_MODE" != --wifi-config-only ]]; then
            printf 'Using existing app/wifi.conf.\n'
            return
        fi
        source="$target"
    fi
    [[ -r "$source" ]] || die 'Missing app/wifi.conf.example. Restore it from the project checkout.'
    if [[ -t 0 ]]; then
        while true; do
            if ! IFS= read -rs -p 'Hotspot password (8–63 ASCII characters, Enter for random): ' password; then
                die 'No hotspot password input received.'
            fi
            printf '\n'
            [[ -z "$password" || "$password" =~ ^[[:print:]]{8,63}$ ]] && break
            printf 'Enter 8–63 printable ASCII characters, or leave it blank.\n'
        done
    elif [[ -f "$target" ]]; then
        printf 'Using existing app/wifi.conf. Run interactively to change its password.\n'
        return
    fi
    # Escape a Kconfig string without passing the password to another process.
    password=${password//\\/\\\\}
    password=${password//\"/\\\"}
    umask 077
    temp="$(mktemp "$WORKSPACE/app/.wifi-conf.XXXXXXXX")"
    trap 'rm -f -- "$temp"' EXIT
    {
        sed '/^CONFIG_SENSOR_WIFI_PASSWORD=/d' "$source"
        printf 'CONFIG_SENSOR_WIFI_PASSWORD="%s"\n' "$password"
    } > "$temp"
    mv -f -- "$temp" "$target"
    printf 'Saved private app/wifi.conf.\n'
)

if [[ "$DOWNLOAD_MODE" == --wifi-config-only ]]; then
    stage 'Wi-Fi hotspot configuration'
    configure_wifi
    exit 0
fi

# Validate the host and requested timeout before creating files or running sudo.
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
WORKSPACE="$(realpath -m -- "$WORKSPACE")"
[[ "$WORKSPACE" != / && "$WORKSPACE" != "$HOME" && ! "$WORKSPACE" =~ [[:space:]] ]] \
    || die 'The project must be in a dedicated directory without whitespace.'
setup_environment
mkdir -p "$WORKSPACE/install-logs"
LOG_FILE="$(mktemp "$WORKSPACE/install-logs/install-XXXXXXXX.log")"
# Send stdout and stderr through tee so progress stays visible in the terminal
# and the same output is available for troubleshooting after the run.
exec > >(tee -a "$LOG_FILE") 2>&1
printf 'Workspace: %s\nLog: %s\n' "$WORKSPACE" "$LOG_FILE"

# Recovery modes retry just the requested download stage and then exit.
case "$DOWNLOAD_MODE" in
    --fetch-blobs-only)
        stage 'Espressif binary blob downloads'
        fetch_blobs
        exit 0 ;;
    --sdk-only)
        stage 'Zephyr SDK'
        install_sdk
        exit 0 ;;
esac

stage 'Wi-Fi hotspot configuration'
configure_wifi

if (( ! SKIP_PACKAGES )); then
    stage 'Ubuntu packages'
    sudo -v
    # Parse both traditional .list files and deb822 .sources files.
    UPDATE_COMPONENTS="$(python_support apt-components "$VERSION_CODENAME-updates")"
    if [[ -z "$UPDATE_COMPONENTS" ]]; then
        # Ubuntu amd64 and arm64 use different archive hosts. Add an update
        # source only if one is missing. An existing source is checked below.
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
    # Install the host build tools, Python support, and a serial monitor.
    # The amd64 host gets multilib packages for builds that use 32-bit host tools.
    PACKAGES=(git cmake ninja-build gperf ccache dfu-util device-tree-compiler
        wget python3-dev python3-venv python3-tk xz-utils file make gcc g++
        libsdl2-dev libmagic1 usbutils picocom ca-certificates)
    if [[ "$HOST_ARCH" == amd64 ]]; then
        PACKAGES+=(gcc-multilib g++-multilib)
    fi
    # --no-remove stops resolution that would remove installed packages.
    sudo apt-get install -y --no-remove --no-install-recommends "${PACKAGES[@]}"
    # Ubuntu grants access to the board's serial device through dialout.
    # A new login may be needed before the current user gets that access.
    if ! id -nG "$(id -un)" | tr ' ' '\n' | grep -qx dialout; then
        sudo usermod -aG dialout "$(id -un)"
        printf 'Added dialout membership; logout/login may be needed before serial access.\n'
    fi
fi

stage 'Host tool versions'
# Apply minimum version checks even if the APT package stage was skipped.
python3 -c 'import sys; assert sys.version_info >= (3, 10), "Python 3.10+ required"'
CMAKE_VERSION="$(cmake --version | head -n 1 | awk '{print $3}')"
DTC_VERSION="$(dtc --version | awk '{print $NF}')"
dpkg --compare-versions "$CMAKE_VERSION" ge 3.20.5 || die 'CMake 3.20.5+ required.'
dpkg --compare-versions "$DTC_VERSION" ge 1.4.6 || die 'Devicetree compiler 1.4.6+ required.'

stage 'Python virtual environment and Zephyr workspace'
# Install west into the project's .venv so it uses the same Python environment
# as Zephyr's build scripts and the ESP32 serial tools.
if [[ ! -d "$WORKSPACE/.venv" ]]; then
    python3 -m venv "$WORKSPACE/.venv"
fi
[[ -x "$WORKSPACE/.venv/bin/python" ]] || die 'Existing project .venv is incomplete; repair it before retrying.'
# shellcheck disable=SC1091
source "$WORKSPACE/.venv/bin/activate"
python -m pip install --upgrade pip
python -m pip install west
if [[ ! -d "$WORKSPACE/.west" ]]; then
    # On a fresh workspace, west init fetches the pinned manifest repository.
    [[ ! -e "$WORKSPACE/zephyr" ]] || die 'Found zephyr without .west; repair the project west workspace before retrying.'
    west init -m https://github.com/zephyrproject-rtos/zephyr --mr v4.2.0 "$WORKSPACE"
fi
cd "$WORKSPACE"
# Validate the existing Zephyr checkout before resolving its module revisions.
[[ "$(west config manifest.path)" == zephyr ]] || die 'Existing workspace uses a different manifest path.'
[[ "$(git -C zephyr rev-parse HEAD)" == "$(git -C zephyr rev-parse 'v4.2.0^{commit}')" ]] \
    || die 'Existing project Zephyr checkout is not v4.2.0. No checkout was overwritten.'
[[ -z "$(git -C zephyr status --porcelain --untracked-files=no)" ]] \
    || die 'Existing Zephyr checkout has tracked changes; save them before retrying.'
west update
# ZEPHYR_BASE locates this checkout without writing ~/.cmake/package entries.
west packages pip --install
stage 'ESP32 flashing and serial dependencies'
# Install the pinned host tools used for flash detection and serial verification.
python -m pip install -r "$WORKSPACE/requirements-esp32.txt"
python -c 'import serial, esptool'
python -m esptool version

stage 'Zephyr SDK'
cd "$WORKSPACE/zephyr"
install_sdk
stage 'Espressif binary blob downloads'
fetch_blobs

stage 'Build ESP32 Hello World'
# Use a pristine directory for the sample so it cannot reuse an earlier app's
# configuration. procpu chooses the primary CPU and --no-sysbuild selects a
# standalone image using the board's simple boot flow.
BUILD_DIR="$WORKSPACE/build/esp32-hello"
west build -p always -d "$BUILD_DIR" -b esp32_devkitc/esp32/procpu \
    --no-sysbuild samples/hello_world -- -DCONFIG_ESP_SPIRAM=n
[[ -s "$BUILD_DIR/zephyr/zephyr.bin" ]] || die 'Build did not produce zephyr.bin.'
if ((BUILD_ONLY)); then
    # This exit is before any attempt to identify, flash, or reset a board.
    printf '\nBuild complete: %s\nBoard has not been flashed or verified.\n' "$BUILD_DIR/zephyr/zephyr.bin"
    exit 0
fi

stage 'Identify ESP32 and check flash capacity'
# Resolve the port, then ask the bootloader about the chip before writing any
# firmware. The DevKitC build used here assumes a 4 MiB flash layout.
if [[ -z "$PORT" ]]; then
    PORT="$(python_support detect-port)"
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
# Let west's ESP32 runner use the image offsets and flash parameters generated
# for this build. The baud rate is shared with the subsequent console check.
west flash -d "$BUILD_DIR" --runner esp32 --esp-device "$PORT" --esp-baud-rate 115200

stage 'Verify Hello World over serial'
# A completed upload checks the write step. The serial check confirms the
# ESP32 actually boots the newly flashed Zephyr sample.
printf 'Release BOOT. If automatic reset fails, press EN/RESET during the next %s seconds.\n' "$VERIFY_TIMEOUT"
SERIAL_LOG="$WORKSPACE/install-logs/serial-$(basename "$LOG_FILE")"
python_support verify "$PORT" "$VERIFY_TIMEOUT" "$SERIAL_LOG"
printf '\nSUCCESS: Zephyr Hello World received from %s.\nSerial log: %s\n' "$PORT" "$SERIAL_LOG"
