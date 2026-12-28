package com.example.esp32_sensor_android_app

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class WeatherReadingTest {
    private val packet = byteArrayOf(
        1, 7, 0, 0, 0, 0,
        0x2e, 0xfb.toByte(),       // -12.34 °C
        0x2e, 0x16,                // 56.78 % RH
        0xcd.toByte(), 0x8b.toByte(), 0x01, 0x00 // 101325 Pa
    )

    @Test
    fun decodesVersionOneInLittleEndianOrder() {
        assertEquals(WeatherReading(-12.34, 56.78, 1013.25, false), WeatherReading.decode(packet))
    }

    @Test
    fun honorsValidityAndDisabledFlags() {
        packet[1] = 4
        assertEquals(WeatherReading(null, null, 1013.25, false), WeatherReading.decode(packet))
        packet[1] = 15
        assertEquals(WeatherReading(null, null, null, true), WeatherReading.decode(packet))
    }

    @Test
    fun rejectsTruncatedAndUnknownPackets() {
        assertNull(WeatherReading.decode(packet.copyOf(13)))
        packet[0] = 2
        assertNull(WeatherReading.decode(packet))
    }
}
