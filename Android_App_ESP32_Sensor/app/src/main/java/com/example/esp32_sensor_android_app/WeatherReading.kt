package com.example.esp32_sensor_android_app

import java.nio.ByteBuffer
import java.nio.ByteOrder

/** Decoded form of the ESP32's compact BLE weather packet. Null fields are unavailable. */
internal data class WeatherReading(
    val temperatureC: Double?,
    val humidityPercent: Double?,
    val pressureHpa: Double?,
    val weatherDisabled: Boolean
) {
    companion object {
        fun decode(packet: ByteArray): WeatherReading? {
            // Version 1 of the ESP32 weather characteristic.
            if (packet.size != 14 || packet[0] != 1.toByte()) return null
            val flags = packet[1].toInt()
            if (flags and 8 != 0) return WeatherReading(null, null, null, true)

            // Bytes 2–5 contain the board's sample uptime. The measurements start at byte 6.
            val data = ByteBuffer.wrap(packet).order(ByteOrder.LITTLE_ENDIAN)
            return WeatherReading(
                temperatureC = if (flags and 1 != 0) data.getShort(6) / 100.0 else null,
                humidityPercent = if (flags and 2 != 0) {
                    data.getShort(8).toUShort().toInt() / 100.0
                } else null,
                pressureHpa = if (flags and 4 != 0) {
                    data.getInt(10).toUInt().toLong() / 100.0
                } else null,
                weatherDisabled = false
            )
        }
    }
}
