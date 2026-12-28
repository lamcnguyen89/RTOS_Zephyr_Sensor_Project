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
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.semantics.LiveRegionMode
import androidx.compose.ui.semantics.liveRegion
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.tooling.preview.Preview
import androidx.compose.ui.unit.dp
import androidx.core.location.LocationManagerCompat
import androidx.lifecycle.ViewModelProvider
import com.example.esp32_sensor_android_app.ui.theme.ESP32_Sensor_Android_AppTheme
import java.util.Locale

class MainActivity : ComponentActivity() {
    private val bluetooth by lazy { ViewModelProvider(this)[WeatherBluetooth::class.java] }
    private val requiredPermissions: Array<String>
        get() = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            arrayOf(Manifest.permission.BLUETOOTH_SCAN, Manifest.permission.BLUETOOTH_CONNECT)
        } else {
            arrayOf(Manifest.permission.ACCESS_FINE_LOCATION)
        }

    private val permissions = registerForActivityResult(ActivityResultContracts.RequestMultiplePermissions()) {
        if (requiredPermissions.all(::isGranted)) {
            connect()
        } else {
            val permission = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) "Nearby devices" else "Location"
            bluetooth.disconnect("Allow $permission in Android settings for ESP32 Weather.")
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
                WeatherScreen(bluetooth.state) {
                    if (bluetooth.state.phase == ConnectionPhase.DISCONNECTED) connect()
                    else bluetooth.disconnect()
                }
            }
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

@Composable
private fun WeatherScreen(state: WeatherState, onConnectionClick: () -> Unit) {
    Scaffold { padding ->
        Box(
            Modifier.fillMaxSize().padding(padding).verticalScroll(rememberScrollState()),
            contentAlignment = Alignment.TopCenter
        ) {
            Column(
                Modifier.widthIn(max = 560.dp).fillMaxWidth().padding(horizontal = 20.dp, vertical = 24.dp),
                verticalArrangement = Arrangement.spacedBy(12.dp)
            ) {
                ConnectionCard(state, onConnectionClick)
                Spacer(Modifier.size(2.dp))
                ReadingCard("Temperature", state.reading?.temperatureC, "°C")
                ReadingCard("Humidity", state.reading?.humidityPercent, "% RH")
                ReadingCard("Pressure", state.reading?.pressureHpa, "hPa")
            }
        }
    }
}

@Composable
private fun ConnectionCard(state: WeatherState, onConnectionClick: () -> Unit) {
    val status = when (state.phase) {
        ConnectionPhase.DISCONNECTED -> "Disconnected"
        ConnectionPhase.SCANNING -> "Scanning"
        ConnectionPhase.CONNECTING -> "Connecting"
        ConnectionPhase.STREAMING -> "Live"
    }
    val buttonLabel = when (state.phase) {
        ConnectionPhase.DISCONNECTED -> "Connect"
        ConnectionPhase.SCANNING, ConnectionPhase.CONNECTING -> "Cancel"
        ConnectionPhase.STREAMING -> "Disconnect"
    }
    val mint = Color(0xFFBAEFE0)
    Column(
        Modifier.fillMaxWidth().clip(RoundedCornerShape(28.dp))
            .background(Brush.linearGradient(listOf(Color(0xFF132B39), Color(0xFF175248))))
            .padding(24.dp),
        verticalArrangement = Arrangement.spacedBy(12.dp)
    ) {
        Text("ESP32 Weather", style = MaterialTheme.typography.headlineMedium, color = Color.White)
        Row(
            Modifier.semantics { liveRegion = LiveRegionMode.Polite },
            horizontalArrangement = Arrangement.spacedBy(7.dp),
            verticalAlignment = Alignment.CenterVertically
        ) {
            val indicator = if (state.phase == ConnectionPhase.STREAMING) mint else Color(0xFFD9DFEA)
            Box(Modifier.size(8.dp).background(indicator, CircleShape))
            Text(status, style = MaterialTheme.typography.labelLarge, color = indicator)
        }
        Text(state.message, style = MaterialTheme.typography.bodyMedium, color = Color(0xFFDDE9E9))
        Button(
            onClick = onConnectionClick,
            modifier = Modifier.fillMaxWidth(),
            colors = ButtonDefaults.buttonColors(containerColor = mint, contentColor = Color(0xFF112D29))
        ) {
            Text(buttonLabel)
        }
    }
}

@Composable
private fun ReadingCard(label: String, value: Double?, unit: String) {
    val number = value?.let { String.format(Locale.getDefault(), "%.2f", it) }
    Surface(
        modifier = Modifier.fillMaxWidth(),
        color = MaterialTheme.colorScheme.surfaceContainer,
        shape = RoundedCornerShape(20.dp)
    ) {
        Column(Modifier.padding(horizontal = 20.dp, vertical = 12.dp)) {
            Text(label, style = MaterialTheme.typography.titleSmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                Text(
                    number ?: "—",
                    style = MaterialTheme.typography.headlineMedium,
                    fontWeight = FontWeight.SemiBold
                )
                if (number != null) Text(unit, style = MaterialTheme.typography.bodyMedium)
            }
        }
    }
}

@Preview(showBackground = true)
@Composable
private fun WeatherPreview() {
    ESP32_Sensor_Android_AppTheme {
        WeatherScreen(
            WeatherState(
                ConnectionPhase.STREAMING,
                "Receiving readings from Sensor-ESP32.",
                WeatherReading(25.34, 54.78, 1013.65, false)
            )
        ) {}
    }
}
