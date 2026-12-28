package com.example.esp32_sensor_android_app

import android.annotation.SuppressLint
import android.app.Application
import android.bluetooth.BluetoothDevice
import android.bluetooth.BluetoothGatt
import android.bluetooth.BluetoothGattCallback
import android.bluetooth.BluetoothGattCharacteristic
import android.bluetooth.BluetoothGattDescriptor
import android.bluetooth.BluetoothManager
import android.bluetooth.BluetoothProfile
import android.bluetooth.BluetoothStatusCodes
import android.bluetooth.le.BluetoothLeScanner
import android.bluetooth.le.ScanCallback
import android.bluetooth.le.ScanFilter
import android.bluetooth.le.ScanResult
import android.bluetooth.le.ScanSettings
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.os.ParcelUuid
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.lifecycle.AndroidViewModel
import java.util.UUID

private val serviceUuid = UUID.fromString("f0909608-3c12-40af-8fda-06757647351f")
private val weatherUuid = UUID.fromString("f0909609-3c12-40af-8fda-06757647351f")
private val clientConfigUuid = UUID.fromString("00002902-0000-1000-8000-00805f9b34fb")

internal enum class ConnectionPhase { DISCONNECTED, SCANNING, CONNECTING, STREAMING }

internal data class WeatherState(
    val phase: ConnectionPhase = ConnectionPhase.DISCONNECTED,
    val message: String = "Connect to see the latest readings.",
    val reading: WeatherReading? = null
)

// MainActivity requests Bluetooth permissions before calling scan. Handle revocation
// here as well since a permission can change while a connection is active.
@SuppressLint("MissingPermission")
internal class WeatherBluetooth(application: Application) : AndroidViewModel(application) {
    private val main = Handler(Looper.getMainLooper())
    private val adapter = application.getSystemService(BluetoothManager::class.java)?.adapter
    private var scanner: BluetoothLeScanner? = null
    private var scanCallback: ScanCallback? = null
    private var gatt: BluetoothGatt? = null
    private var timeout: Runnable? = null

    var state by mutableStateOf(WeatherState())
        private set

    fun scan() {
        if (state.phase != ConnectionPhase.DISCONNECTED) return
        val activeScanner = adapter?.bluetoothLeScanner
        if (activeScanner == null) {
            disconnect("Bluetooth is unavailable. Turn it on and try again.")
            return
        }

        val callback = object : ScanCallback() {
            override fun onScanResult(callbackType: Int, result: ScanResult) {
                main.post {
                    if (scanCallback === this) connect(result.device)
                }
            }

            override fun onScanFailed(errorCode: Int) {
                main.post {
                    if (scanCallback === this) disconnect("Bluetooth scan failed (code $errorCode).")
                }
            }
        }
        scanner = activeScanner
        scanCallback = callback
        state = WeatherState(ConnectionPhase.SCANNING, "Looking for Sensor-ESP32 nearby.")
        val filter = ScanFilter.Builder().setServiceUuid(ParcelUuid(serviceUuid)).build()
        val settings = ScanSettings.Builder().setScanMode(ScanSettings.SCAN_MODE_LOW_LATENCY).build()
        bluetoothOperation {
            activeScanner.startScan(listOf(filter), settings, callback)
            expectWithin(12_000, "Sensor-ESP32 was not found. Check its power and disconnect nRF Connect.")
        }
    }

    @Suppress("DEPRECATION")
    private fun connect(device: BluetoothDevice) {
        stopScan()
        state = WeatherState(ConnectionPhase.CONNECTING, "Connecting to Sensor-ESP32.")
        bluetoothOperation {
            gatt = device.connectGatt(getApplication(), false, callback, BluetoothDevice.TRANSPORT_LE)
            if (gatt == null) {
                disconnect("Could not connect to Sensor-ESP32.")
            } else {
                expectWithin(15_000, "Connection timed out. Disconnect nRF Connect and try again.")
            }
        }
    }

    private val callback = object : BluetoothGattCallback() {
        override fun onConnectionStateChange(connection: BluetoothGatt, status: Int, newState: Int) {
            withConnection(connection) {
                when {
                    status != BluetoothGatt.GATT_SUCCESS ->
                        disconnect("Bluetooth connection ended (code $status). Try connecting again.")
                    newState == BluetoothProfile.STATE_DISCONNECTED ->
                        disconnect("Sensor-ESP32 disconnected.")
                    newState == BluetoothProfile.STATE_CONNECTED ->
                        if (!connection.discoverServices()) disconnect("Could not discover sensor services.")
                }
            }
        }

        override fun onServicesDiscovered(connection: BluetoothGatt, status: Int) {
            withConnection(connection) {
                if (status == BluetoothGatt.GATT_SUCCESS) subscribe(connection)
                else disconnect("Sensor service discovery failed (code $status).")
            }
        }

        override fun onDescriptorWrite(connection: BluetoothGatt, descriptor: BluetoothGattDescriptor, status: Int) {
            withConnection(connection) {
                if (descriptor.uuid == clientConfigUuid) {
                    if (status != BluetoothGatt.GATT_SUCCESS) {
                        disconnect("Could not subscribe to readings (code $status).")
                    } else if (state.phase == ConnectionPhase.CONNECTING) {
                        state = WeatherState(ConnectionPhase.CONNECTING, "Waiting for the first reading.")
                        expectWithin(8_000, "No readings arrived from Sensor-ESP32.")
                    }
                }
            }
        }

        override fun onCharacteristicChanged(
            connection: BluetoothGatt,
            characteristic: BluetoothGattCharacteristic,
            value: ByteArray
        ) {
            if (characteristic.uuid == weatherUuid) receive(connection, value)
        }

        @Deprecated("Used by Android 12 and earlier")
        @Suppress("DEPRECATION")
        override fun onCharacteristicChanged(connection: BluetoothGatt, characteristic: BluetoothGattCharacteristic) {
            if (characteristic.uuid == weatherUuid) {
                characteristic.value?.copyOf()?.let { receive(connection, it) }
            }
        }
    }

    @Suppress("DEPRECATION")
    private fun subscribe(connection: BluetoothGatt) {
        val characteristic = connection.getService(serviceUuid)?.getCharacteristic(weatherUuid)
        val config = characteristic?.getDescriptor(clientConfigUuid)
        if (characteristic == null || config == null) {
            disconnect("This device does not expose the ESP32 weather stream.")
            return
        }
        if (!connection.setCharacteristicNotification(characteristic, true)) {
            disconnect("Could not turn on weather notifications.")
            return
        }
        val value = BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE
        val queued = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            connection.writeDescriptor(config, value) == BluetoothStatusCodes.SUCCESS
        } else {
            config.value = value
            connection.writeDescriptor(config)
        }
        if (!queued) disconnect("Could not subscribe to weather notifications.")
    }

    private fun receive(connection: BluetoothGatt, value: ByteArray) {
        withConnection(connection) {
            val reading = WeatherReading.decode(value)
            if (reading == null) {
                disconnect("The ESP32 sent an unsupported weather packet.")
            } else {
                val message = when {
                    reading.weatherDisabled -> "Weather sensor is disabled on the ESP32."
                    reading.temperatureC == null && reading.humidityPercent == null &&
                        reading.pressureHpa == null -> "The ESP32 reports no available weather readings."
                    else -> "Receiving readings from Sensor-ESP32."
                }
                state = WeatherState(ConnectionPhase.STREAMING, message, reading)
                expectWithin(8_000, "Readings stopped. Connect again to resume.")
            }
        }
    }

    private fun withConnection(connection: BluetoothGatt, action: () -> Unit) {
        main.post {
            if (gatt === connection) bluetoothOperation(action)
        }
    }

    private fun bluetoothOperation(action: () -> Unit) {
        try {
            action()
        } catch (_: SecurityException) {
            disconnect("Allow Bluetooth access in the app’s Android permissions.")
        }
    }

    private fun expectWithin(delay: Long, message: String) {
        timeout?.let(main::removeCallbacks)
        timeout = Runnable { disconnect(message) }.also { main.postDelayed(it, delay) }
    }

    private fun stopScan() {
        val previous = scanCallback
        val activeScanner = scanner
        scanCallback = null
        scanner = null
        if (previous != null) {
            try {
                activeScanner?.stopScan(previous)
            } catch (_: SecurityException) {
                // Android already revoked scan access.
            }
        }
    }

    fun disconnect(message: String = "Connect to see the latest readings.") {
        timeout?.let(main::removeCallbacks)
        timeout = null
        stopScan()
        val connection = gatt
        gatt = null
        state = WeatherState(message = message)
        if (connection != null) {
            try {
                connection.close()
            } catch (_: SecurityException) {
                // Android already revoked connection access.
            }
        }
    }

    override fun onCleared() = disconnect()
}
