# Setting Up Ubuntu and Android Phone Development Environment


To develop Android apps on Ubuntu, the standard stack is **Android Studio** (for Kotlin/Java/Jetpack Compose, Gradle, and SDK management), **KVM** (for hardware-accelerated emulators), and **ADB + udev rules** (for physical device debugging).

### 0. Set up Android Device

## Setting Up the Android Phone

1. Enable Developer Mode on the Android Phone. On your android device, go to Settings->About Phone/Tablet-> <Build Number> and click on Build Number until developer mode is enabled.

2. Enable USB Debugging in the Developer Mode Window on your Android Device. Go to Settings-> System-> <Developer Mode> to enable USB Debugging

3. Connect Android Device to computer using USB

### 1. Install Prerequisites & Verify Virtualization

Open a terminal and install base dependencies, a JDK (Android Studio bundles a JBR, though having a system OpenJDK handy is useful for CLI/Gradle tasks), and KVM tools for emulator speed:

```bash
sudo apt update
sudo apt install -y qemu-kvm libvirt-daemon-system libvirt-clients bridge-utils cpu-checker unzip wget curl
sudo adduser "$USER" kvm
sudo adduser "$USER" libvirt

```

Verify virtualization is active before launching emulators:

```bash
kvm-ok

```

*Verification:* `kvm-ok` reports that KVM acceleration can be used (`/dev/kvm exists`). If not, enable VT-x (Intel) or AMD-V (AMD) in your BIOS/UEFI.

### 2. Install Android Studio

Pick one installation path:

* **Tarball (cleanest control over paths & updates):** Download the Linux `.tar.gz` from Google's Android Studio site, extract to `/opt`, and launch `/opt/android-studio/bin/studio.sh`.
* **Snap (fastest install):**
```bash
sudo snap install android-studio --classic

```



*Verification:* Launching `android-studio` (or `studio.sh`) opens the First-Run Setup Wizard without missing-library errors.

### 3. Install SDK, Build Tools & Environment Variables

Complete the Setup Wizard to populate `~/Android/Sdk` (or install specific API levels/build tools via **SDK Manager** inside Android Studio). Add SDK paths to `~/.bashrc` so `adb` and CLI tools work everywhere:

```bash
cat << 'EOF' >> ~/.bashrc
export ANDROID_HOME="$HOME/Android/Sdk"
export ANDROID_SDK_ROOT="$HOME/Android/Sdk"
export PATH="$PATH:$ANDROID_HOME/platform-tools:$ANDROID_HOME/cmdline-tools/latest/bin:$ANDROID_HOME/emulator"
EOF
source ~/.bashrc

```

*Verification:* `adb version` prints the installed Android Debug Bridge version.

### 4. Configure USB Debugging (`udev` Rules) for Physical Devices

Linux often blocks non-root access to Android USB interfaces unless udev rules are set:

1. Enable **Developer options** and **USB debugging** on the phone.
2. Add your user to `plugdev` and configure udev rules (e.g., `android-sdk-platform-tools-common` if available in your Ubuntu release, or a `/etc/udev/rules.d/51-android.rules` rule matching your device's vendor/mode).
3. Reload rules and replug the cable:
```bash
sudo udevadm control --reload-rules && sudo udevadm trigger
adb kill-server && adb start-server && adb devices

```



*Verification:* `adb devices` lists your device serial with `device` (not `unauthorized` or blank) after accepting the RSA prompt on the phone.

### 5. Create an Emulator or Smoke-Test a Build

* **Emulator:** Open **Tools → Device Manager**, create an x86_64 virtual device, and boot it.
* **Project check:** Create a **Basic Activity / Empty Activity** template and run a Gradle sync + debug build.

1. **Verify KVM & Group Membership:** 2 min.
Run kvm-ok and confirm your account is in the kvm and libvirt groups (re-login if newly added).
*Verification:* /dev/kvm is accessible without sudo and kvm-ok exits cleanly.


2. **Install Android Studio & SDK Components:** 10–20 min.
Install Android Studio, run the wizard, and install at least one Platform SDK, Build-Tools, and Platform-Tools package.
*Verification:* adb version succeeds in a fresh terminal.


3. **Connect Target (AVD or Hardware):** 5 min.
Boot an AVD in Device Manager or attach a USB-debug-enabled phone with udev rules applied.
*Verification:* adb devices shows an online target ready for deployment.

