# Build and install Midnight Sensor Display on your phone

Android Studio can build, install, and launch the app on your phone over USB. Once installed, the app receives temperature, humidity, and pressure from the ESP32 over Bluetooth.

## Open the Android project

1. In Android Studio, choose **File → Open**, or **Open** on the welcome screen.
2. Select `RTOS_Zephyr_Sensor_Project/Android_App_ESP32_Sensor`. This is the folder that contains `settings.gradle.kts` and `gradlew`.
3. Wait for Gradle sync to finish. The first sync may download Gradle and dependencies. If Android Studio prompts you to install an Android SDK component, follow the prompt and let sync finish. See [Android Studio’s guide to configuring the build](https://developer.android.com/build).

## Set up your Pixel for USB debugging

If you’ve already enabled USB debugging and authorized this computer, plug in your phone and choose a build method below.

1. On the Pixel, open **Settings → About phone** and tap **Build number** seven times. Enter your screen-lock PIN if prompted.
2. Open **Settings → System → Developer options** and turn on **USB debugging**. You can also search Settings for **USB debugging**.
3. Connect the unlocked phone to your computer with a USB data cable. When the phone asks **Allow USB debugging?**, tap **Allow** for your development computer. See [Android’s Developer options guide](https://developer.android.com/studio/debug/dev-options).

## Build and install from the terminal

From the repository root, run:

```bash
./scripts/install_android_app.sh
```

The [script](../scripts/install_android_app.sh) runs the project's Gradle Wrapper
to build a debug APK, then installs it with `adb install -r`. This updates the
app in place and keeps its data. Open **Midnight Sensor Display** on the phone
when the install finishes. Use `--install-only` if you already built the APK,
or `--serial DEVICE` to choose a phone when more than one is connected. Find
device serials with `adb devices` using the ADB executable in your SDK's
`platform-tools` folder. See [Build from the command line](https://developer.android.com/build/building-cmdline).

## Build and run in Android Studio

1. In Android Studio’s top toolbar, select the **app** run configuration.
2. Select your **Pixel 3a XL** in the device dropdown.
3. Click **Run ▶**. Android Studio builds a debug APK, installs it, and opens **Midnight Sensor Display** on the phone. After changing the code, save the files and click **Run ▶** again to install the updated build. See [Build and run your app](https://developer.android.com/studio/run).

## Check the live readings

1. Make sure the ESP32 is powered on and running the Bluetooth-enabled firmware. If nRF Connect is connected to **Sensor-ESP32**, tap **Disconnect** there first. The ESP32 accepts one BLE client at a time.
2. Open **Midnight Sensor Display**. The dashboard opens and connects automatically. Allow **Nearby devices** access if prompted. If Android asks you to pair, leave contacts and call-history sharing unchecked and tap **Pair**.
3. Look for **Live** and the current readings. Use the dashboard tabs for motion and light readings, GPS and compass, tracking, calibration, and device settings. You can unplug the phone’s USB cable after installation and keep receiving readings over Bluetooth.
4. If a connection fails, tap **Connect** above the dashboard to retry. Flash the current ESP32 firmware if the app asks for an update.

## Troubleshooting

- **The phone is missing from the device dropdown.** Unlock it, check that USB debugging is enabled, and try another data cable or USB port. If Android Studio reports a USB permission issue on Ubuntu, see [Google’s Linux steps for connecting a physical device](https://developer.android.com/studio/run/device).
- **Gradle sync or the build fails.** Open **View → Tool Windows → Build**. Expand the failed step in **Sync** or **Build Output** to read the error. If the error names a missing SDK platform, check **Tools → SDK Manager** for that platform. See [Monitor the build process](https://developer.android.com/studio/run#monitor).
- **The app cannot find Sensor-ESP32.** Turn on Bluetooth, check the app’s **Nearby devices** permission, and confirm that nRF Connect has disconnected.
- **The app shows Live with dashes.** Read the status message under **Live**. If it says the weather sensor is disabled, turn on **Weather** in the ESP32’s web or USB dashboard under **Settings**.
