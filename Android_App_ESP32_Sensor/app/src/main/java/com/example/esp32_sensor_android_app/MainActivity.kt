package com.example.esp32_sensor_android_app

import android.Manifest
import android.app.Activity
import android.bluetooth.BluetoothAdapter
import android.bluetooth.BluetoothManager
import android.content.Intent
import android.content.pm.PackageManager
import android.location.LocationManager
import android.os.Build
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.semantics.LiveRegionMode
import androidx.compose.ui.semantics.liveRegion
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.unit.dp
import androidx.core.location.LocationManagerCompat
import androidx.lifecycle.ViewModelProvider
import com.example.esp32_sensor_android_app.ui.theme.ESP32_Sensor_Android_AppTheme

/** Hosts the shared dashboard and handles Android permission and Bluetooth prompts. */
class MainActivity : ComponentActivity() {
    // The ViewModel keeps the BLE session when Android recreates the Activity.
    private val bluetooth by lazy { ViewModelProvider(this)[WeatherBluetooth::class.java] }
    private val requiredPermissions: Array<String>
        get() = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            arrayOf(Manifest.permission.BLUETOOTH_SCAN, Manifest.permission.BLUETOOTH_CONNECT)
        } else {
            arrayOf(Manifest.permission.ACCESS_FINE_LOCATION)
        }

    // Continue the same connection attempt after Android answers a permission prompt.
    private val permissions = registerForActivityResult(ActivityResultContracts.RequestMultiplePermissions()) {
        if (requiredPermissions.all(::isGranted)) {
            connect()
        } else {
            val permission = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) "Nearby devices" else "Location"
            bluetooth.disconnect("Allow $permission in Android settings for ${getString(R.string.app_name)}.")
        }
    }

    private val enableBluetooth = registerForActivityResult(ActivityResultContracts.StartActivityForResult()) {
        if (it.resultCode == Activity.RESULT_OK) connect()
        else bluetooth.disconnect("Turn on Bluetooth to connect to Sensor-ESP32.")
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        enableEdgeToEdge()
        setContent {
            ESP32_Sensor_Android_AppTheme {
                Scaffold { padding ->
                    Column(Modifier.fillMaxSize().padding(padding)) {
                        val state = bluetooth.state
                        // Android owns connection prompts and retry controls above the WebView.
                        if (!state.dashboardAvailable) {
                            Surface {
                                Row(
                                    Modifier.fillMaxWidth().padding(horizontal = 16.dp, vertical = 8.dp),
                                    verticalAlignment = Alignment.CenterVertically
                                ) {
                                    val message = if (state.phase == ConnectionPhase.STREAMING) {
                                        "Update the ESP32 firmware to use the dashboard."
                                    } else state.message
                                    Text(
                                        message,
                                        Modifier.weight(1f).semantics { liveRegion = LiveRegionMode.Polite }
                                    )
                                    if (state.phase == ConnectionPhase.DISCONNECTED) {
                                        TextButton(onClick = ::connect) { Text("Connect") }
                                    }
                                }
                            }
                        }
                        BluetoothDashboard(bluetooth, Modifier.weight(1f))
                    }
                }
            }
        }
        // Start once per ViewModel. A rotation should keep the current scan or connection.
        if (!bluetooth.attemptedInitialConnection) {
            bluetooth.attemptedInitialConnection = true
            connect()
        }
    }

    private fun isGranted(permission: String) = checkSelfPermission(permission) == PackageManager.PERMISSION_GRANTED

    private fun connect() {
        val missing = requiredPermissions.filterNot(::isGranted)
        if (missing.isNotEmpty()) {
            permissions.launch(missing.toTypedArray())
            return
        }

        val adapter = getSystemService(BluetoothManager::class.java)?.adapter
        if (adapter == null) {
            bluetooth.disconnect("Bluetooth LE is unavailable on this phone.")
            return
        }
        if (!adapter.isEnabled) {
            enableBluetooth.launch(Intent(BluetoothAdapter.ACTION_REQUEST_ENABLE))
            return
        }
        // Android 11 and earlier tie Bluetooth scanning to the system Location setting.
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.S) {
            val location = getSystemService(LocationManager::class.java)
            if (location == null || !LocationManagerCompat.isLocationEnabled(location)) {
                bluetooth.disconnect("Turn on Location in Android settings to scan for Bluetooth devices.")
                return
            }
        }
        bluetooth.scan()
    }
}
