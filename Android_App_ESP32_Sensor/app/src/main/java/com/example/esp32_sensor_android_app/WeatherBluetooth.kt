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
import java.io.ByteArrayOutputStream
import java.util.UUID

// Match the GATT service and characteristic definitions in app/src/sensor_ble.c.
private val serviceUuid = UUID.fromString("f0909608-3c12-40af-8fda-06757647351f")
private val weatherUuid = UUID.fromString("f0909609-3c12-40af-8fda-06757647351f")
private val requestUuid = UUID.fromString("f090960a-3c12-40af-8fda-06757647351f")
private val responseUuid = UUID.fromString("f090960b-3c12-40af-8fda-06757647351f")
private val clientConfigUuid = UUID.fromString("00002902-0000-1000-8000-00805f9b34fb")

internal enum class ConnectionPhase { DISCONNECTED, SCANNING, CONNECTING, STREAMING }

internal data class WeatherState(
    val phase: ConnectionPhase = ConnectionPhase.DISCONNECTED,
    val message: String = "Connect to see the latest readings.",
    val reading: WeatherReading? = null,
    val dashboardAvailable: Boolean = false
)

// One JSON request can span several acknowledged writes and response notifications.
private class DashboardRequest(val bytes: ByteArray, val reply: (String?, String?) -> Unit) {
    var sent = 0
    var writeAcknowledged = false
    var response: String? = null
    val incoming = ByteArrayOutputStream()
}

/** Owns scanning, the GATT connection, and the JSON transport for the dashboard. */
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
    private var dashboardTimeout: Runnable? = null
    private var pendingDashboard: DashboardRequest? = null
    private var dashboardSubscribed = false
    private var mtu = 23
    var attemptedInitialConnection = false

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
        // Match the advertised service so nearby devices with similar names are ignored.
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

    // Bring up the link in order: MTU negotiation, service discovery, then weather notifications.
    private val callback = object : BluetoothGattCallback() {
        override fun onConnectionStateChange(connection: BluetoothGatt, status: Int, newState: Int) {
            withConnection(connection) {
                when {
                    status != BluetoothGatt.GATT_SUCCESS ->
                        disconnect("Bluetooth connection ended (code $status). Try connecting again.")
                    newState == BluetoothProfile.STATE_DISCONNECTED ->
                        disconnect("Sensor-ESP32 disconnected.")
                    newState == BluetoothProfile.STATE_CONNECTED ->
                        if (!connection.requestMtu(185)) discoverServices(connection)
                }
            }
        }

        override fun onMtuChanged(connection: BluetoothGatt, mtu: Int, status: Int) {
            withConnection(connection) {
                if (status == BluetoothGatt.GATT_SUCCESS) this@WeatherBluetooth.mtu = mtu
                if (state.phase == ConnectionPhase.CONNECTING && activeWeather == null) discoverServices(connection)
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
                if (descriptor.uuid == clientConfigUuid && descriptor.characteristic.uuid == responseUuid) {
                    if (status == BluetoothGatt.GATT_SUCCESS) {
                        dashboardSubscribed = true
                        sendDashboardChunk(connection)
                    } else {
                        failDashboard("Could not secure dashboard access (code $status). Reconnect and accept pairing.")
                    }
                } else if (descriptor.uuid == clientConfigUuid) {
                    if (status != BluetoothGatt.GATT_SUCCESS) {
                        disconnect("Could not subscribe to readings (code $status).")
                    } else if (state.phase == ConnectionPhase.CONNECTING) {
                        state = WeatherState(ConnectionPhase.CONNECTING, "Waiting for the first reading.")
                        expectWithin(8_000, "No readings arrived from Sensor-ESP32.")
                    }
                }
            }
        }

        override fun onCharacteristicWrite(
            connection: BluetoothGatt,
            characteristic: BluetoothGattCharacteristic,
            status: Int
        ) {
            if (characteristic.uuid != requestUuid) return
            withConnection(connection) {
                if (status == BluetoothGatt.GATT_SUCCESS) sendDashboardChunk(connection)
                else failDashboard("The ESP32 rejected the dashboard request (code $status).")
            }
        }

        override fun onCharacteristicChanged(
            connection: BluetoothGatt,
            characteristic: BluetoothGattCharacteristic,
            value: ByteArray
        ) {
            characteristicChanged(connection, characteristic.uuid, value)
        }

        @Deprecated("Used by Android 12 and earlier")
        @Suppress("DEPRECATION")
        override fun onCharacteristicChanged(connection: BluetoothGatt, characteristic: BluetoothGattCharacteristic) {
            characteristic.value?.copyOf()?.let { characteristicChanged(connection, characteristic.uuid, it) }
        }
    }

    private var activeWeather: BluetoothGattCharacteristic? = null

    private fun discoverServices(connection: BluetoothGatt) {
        if (!connection.discoverServices()) disconnect("Could not discover sensor services.")
    }

    private fun characteristicChanged(connection: BluetoothGatt, uuid: UUID, value: ByteArray) {
        when (uuid) {
            weatherUuid -> receive(connection, value)
            responseUuid -> withConnection(connection) { receiveDashboard(value) }
        }
    }

    private fun subscribe(connection: BluetoothGatt) {
        val characteristic = connection.getService(serviceUuid)?.getCharacteristic(weatherUuid)
        activeWeather = characteristic
        if (!enableNotifications(connection, characteristic)) {
            disconnect("Could not subscribe to weather notifications.")
        }
    }

    @Suppress("DEPRECATION")
    private fun enableNotifications(connection: BluetoothGatt, characteristic: BluetoothGattCharacteristic?): Boolean {
        val config = characteristic?.getDescriptor(clientConfigUuid)
        if (characteristic == null || config == null) return false
        // Register for callbacks on Android and enable notifications on the ESP32 via the CCC descriptor.
        if (!connection.setCharacteristicNotification(characteristic, true)) return false
        val value = BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE
        return if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            connection.writeDescriptor(config, value) == BluetoothStatusCodes.SUCCESS
        } else {
            config.value = value
            connection.writeDescriptor(config)
        }
    }

    private fun receive(connection: BluetoothGatt, value: ByteArray) {
        withConnection(connection) {
            // Weather packets establish that the stream is alive. The full UI reads the JSON snapshot.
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
                val service = connection.getService(serviceUuid)
                val dashboardAvailable = service?.getCharacteristic(requestUuid) != null &&
                    service.getCharacteristic(responseUuid) != null
                state = WeatherState(ConnectionPhase.STREAMING, message, reading, dashboardAvailable)
                if (pendingDashboard == null) expectWithin(8_000, "Readings stopped. Connect again to resume.")
            }
        }
    }

    fun requestDashboard(json: String, done: (String?, String?) -> Unit) {
        val connection = gatt
        if (connection == null || !state.dashboardAvailable) {
            done(null, "Connect to an ESP32 with dashboard firmware.")
            return
        }
        // The firmware uses the final newline to detect the end of a fragmented request.
        val bytes = (json + "\n").encodeToByteArray()
        if (bytes.size > 257 || pendingDashboard != null) {
            done(null, "The Bluetooth dashboard cannot accept this request.")
            return
        }
        pendingDashboard = DashboardRequest(bytes, done)
        timeout?.let(main::removeCallbacks)
        // The first dashboard request may have to wait for Android's pairing prompt.
        val delay = if (dashboardSubscribed) 10_000L else 40_000L
        dashboardTimeout = Runnable {
            failDashboard("No reply from the ESP32. Check device state before retrying.")
        }.also { main.postDelayed(it, delay) }
        bluetoothOperation {
            if (dashboardSubscribed) {
                sendDashboardChunk(connection)
            } else if (!enableNotifications(connection, connection.getService(serviceUuid)?.getCharacteristic(responseUuid))) {
                failDashboard("Could not subscribe to the Bluetooth dashboard.")
            }
        }
    }

    @Suppress("DEPRECATION")
    private fun sendDashboardChunk(connection: BluetoothGatt) {
        val pending = pendingDashboard ?: return
        if (pending.sent == pending.bytes.size) {
            pending.writeAcknowledged = true
            finishDashboardIfReady(pending)
            return
        }
        val characteristic = connection.getService(serviceUuid)?.getCharacteristic(requestUuid) ?: return
        // Each ATT write uses three bytes for its opcode and attribute handle.
        val end = minOf(pending.sent + mtu - 3, pending.bytes.size)
        val chunk = pending.bytes.copyOfRange(pending.sent, end)
        val queued = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            connection.writeCharacteristic(characteristic, chunk, BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT) ==
                BluetoothStatusCodes.SUCCESS
        } else {
            characteristic.writeType = BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT
            characteristic.value = chunk
            connection.writeCharacteristic(characteristic)
        }
        if (queued) pending.sent = end else failDashboard("Could not send the dashboard request.")
    }

    private fun receiveDashboard(value: ByteArray) {
        val pending = pendingDashboard ?: return
        if (pending.incoming.size() + value.size > 4098) {
            failDashboard("The ESP32 sent an oversized dashboard reply.")
            return
        }
        pending.incoming.write(value)
        if (pending.incoming.size() < 2) return
        val frame = pending.incoming.toByteArray()
        // The ESP32 prefixes the UTF-8 JSON reply with a two-byte little-endian length.
        val length = (frame[0].toInt() and 255) or ((frame[1].toInt() and 255) shl 8)
        if (length !in 1..4096 || frame.size > length + 2) {
            failDashboard("The ESP32 sent an invalid dashboard reply.")
        } else if (frame.size == length + 2) {
            pending.response = String(frame, 2, length, Charsets.UTF_8)
            finishDashboardIfReady(pending)
        }
    }

    // The final write callback and the last reply notification can arrive in either order.
    private fun finishDashboardIfReady(pending: DashboardRequest) {
        if (!pending.writeAcknowledged || pending.response == null) return
        clearDashboardRequest()?.reply?.invoke(pending.response, null)
        expectWithin(8_000, "Readings stopped. Connect again to resume.")
    }

    private fun clearDashboardRequest(): DashboardRequest? {
        dashboardTimeout?.let(main::removeCallbacks)
        dashboardTimeout = null
        val request = pendingDashboard
        pendingDashboard = null
        return request
    }

    private fun failDashboard(message: String) {
        clearDashboardRequest()?.reply?.invoke(null, message)
        disconnect(message)
    }

    // Serialize state changes on the main thread and ignore callbacks from an old connection.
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
        activeWeather = null
        mtu = 23
        dashboardSubscribed = false
        clearDashboardRequest()?.reply?.invoke(null, message)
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
