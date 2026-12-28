#!/usr/bin/env bash
# Build the Android debug APK and install it through Android Debug Bridge.
# Run adb devices -l to list connected devices. Pass the first column to --serial.
# If adb is not on PATH, run "$HOME/Android/Sdk/platform-tools/adb" devices -l.
# ADB's -d targets one USB device and reports an error when selection is ambiguous.
set -euo pipefail

usage() {
    cat <<'EOF'
Usage: scripts/install_android_app.sh [--serial DEVICE] [--install-only]

Build and install Midnight Sensor Display on one USB-connected Android phone.
Enable USB debugging and authorize this computer on the phone first.

  --serial DEVICE  Use a specific device from adb devices (or set ANDROID_SERIAL).
  --install-only   Install the existing debug APK without rebuilding it.
  -h, --help       Show this help.
EOF
}

die() {
    printf 'Error: %s\n' "$*" >&2
    exit 1
}

serial="${ANDROID_SERIAL:-}"
install_only=false
while (($#)); do
    case "$1" in
        --serial)
            (($# >= 2)) && [[ -n "$2" && "$2" != -* ]] || die '--serial requires an ADB device serial.'
            serial="$2"
            shift 2
            ;;
        --install-only) install_only=true; shift ;;
        -h|--help) usage; exit 0 ;;
        *) die "Unknown option: $1. See --help." ;;
    esac
done

project_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd -P)"
android_project="$project_root/Android_App_ESP32_Sensor"
apk="$android_project/app/build/outputs/apk/debug/app-debug.apk"

# Use the project's Android SDK setup when available. local.properties is per machine.
local_sdk=""
if [[ -f "$android_project/local.properties" ]]; then
    local_sdk="$(sed -n 's/^sdk[.]dir=//p' "$android_project/local.properties")"
fi
sdk="${ANDROID_HOME:-${ANDROID_SDK_ROOT:-${local_sdk:-$HOME/Android/Sdk}}}"
if [[ -x "$sdk/platform-tools/adb" ]]; then
    adb="$sdk/platform-tools/adb"
    export ANDROID_HOME="$sdk"
elif command -v adb >/dev/null; then
    adb="$(command -v adb)"
else
    die 'adb was not found. Install Android SDK Platform-Tools and set ANDROID_HOME or add adb to PATH.'
fi

# Run adb devices -l to list connected devices. Pass the first column to --serial.
# If adb is not on PATH, run "$HOME/Android/Sdk/platform-tools/adb" devices -l.
# ADB's -d targets one USB device and reports an error when selection is ambiguous.
device=(-d)
if [[ -n "$serial" ]]; then
    device=(-s "$serial")
fi
if ! state="$("$adb" "${device[@]}" get-state)" || [[ "$state" != device ]]; then
    "$adb" devices -l >&2
    die 'Connect and unlock the phone, enable USB debugging, and authorize this computer. Use --serial if more than one phone is connected.'
fi

if [[ "$install_only" == false ]]; then
    # On the Ubuntu Snap setup, the IDE's bundled Java can run without opening the GUI.
    studio_java=/snap/android-studio/current/jbr
    if [[ -z "${JAVA_HOME:-}" && -x "$studio_java/bin/java" ]]; then
        export JAVA_HOME="$studio_java"
    fi
    [[ -x "$android_project/gradlew" ]] || die 'The Android Gradle Wrapper is missing or is not executable.'
    printf 'Building the Android debug APK.\n'
    (cd -- "$android_project" && ./gradlew :app:assembleDebug --console=plain)
fi

[[ -s "$apk" ]] || die 'The debug APK is missing. Run this script without --install-only to build it.'
printf 'Installing Midnight Sensor Display.\n'
# Reinstall in place to retain app data and existing permissions.
"$adb" "${device[@]}" install -r "$apk"
