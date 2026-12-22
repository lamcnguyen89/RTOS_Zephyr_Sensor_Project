#!/usr/bin/env bash
# Install the SDK locally without west's global SDK discovery/CMake registration.
set -Eeuo pipefail
SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=zephyr_env.sh
source "$SCRIPT_DIR/zephyr_env.sh"
SDK_VERSION=0.17.2
TOOLCHAIN=xtensa-espressif_esp32_zephyr-elf
case "$(uname -m)" in
    x86_64) SDK_HOST=linux-x86_64 ;;
    aarch64) SDK_HOST=linux-aarch64 ;;
    *) printf 'Unsupported SDK host architecture.\n' >&2; exit 1 ;;
esac
SDK_DIR="$ZEPHYR_SDK_INSTALL_DIR"
DOWNLOADS="$XDG_CACHE_HOME/sdk-downloads"
RELEASE="https://github.com/zephyrproject-rtos/sdk-ng/releases/download/v$SDK_VERSION"
COMPILER="$SDK_DIR/$TOOLCHAIN/bin/$TOOLCHAIN-gcc"
if [[ -f "$SDK_DIR/.project-setup-complete" && -x "$COMPILER" \
      && -f "$SDK_DIR/sdk_version" && "$(cat "$SDK_DIR/sdk_version")" == "$SDK_VERSION" ]]; then
    printf 'Using project SDK: %s\n' "$SDK_DIR"
    exit 0
fi
mkdir -p "$DOWNLOADS"
wget --no-hsts -q --show-progress -O "$DOWNLOADS/sha256.sum.part" "$RELEASE/sha256.sum"
mv "$DOWNLOADS/sha256.sum.part" "$DOWNLOADS/sha256.sum"

download_verified() {
    local filename="$1" checksum
    checksum="$(awk -v name="$filename" '$2 == name || $2 == "*" name {print $1}' "$DOWNLOADS/sha256.sum")"
    [[ "$checksum" =~ ^[[:xdigit:]]{64}$ ]] || { printf 'Missing SDK checksum: %s\n' "$filename" >&2; return 1; }
    if [[ ! -f "$DOWNLOADS/$filename" ]] || \
        ! (cd "$DOWNLOADS" && printf '%s  %s\n' "$checksum" "$filename" | sha256sum --check --status); then
        wget --no-hsts -q --show-progress -O "$DOWNLOADS/$filename.part" "$RELEASE/$filename"
        (cd "$DOWNLOADS" && printf '%s  %s.part\n' "$checksum" "$filename" | sha256sum --check)
        mv "$DOWNLOADS/$filename.part" "$DOWNLOADS/$filename"
    fi
}

SDK_ARCHIVE="zephyr-sdk-${SDK_VERSION}_${SDK_HOST}_minimal.tar.xz"
TOOLCHAIN_ARCHIVE="toolchain_${SDK_HOST}_${TOOLCHAIN}.tar.xz"
download_verified "$SDK_ARCHIVE"
download_verified "$TOOLCHAIN_ARCHIVE"
tar -xf "$DOWNLOADS/$SDK_ARCHIVE" -C "$ZEPHYR_PROJECT_ROOT"
tar -xf "$DOWNLOADS/$TOOLCHAIN_ARCHIVE" -C "$SDK_DIR"
# -h installs host tools in the SDK directory; omit -c (global registration).
"$SDK_DIR/setup.sh" -t "$TOOLCHAIN" -h
[[ -x "$COMPILER" && "$(cat "$SDK_DIR/sdk_version")" == "$SDK_VERSION" ]]
touch "$SDK_DIR/.project-setup-complete"
