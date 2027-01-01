package us.firefly.touch

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import us.firefly.touch.protocol.FireflyDgn
import java.io.File

private fun b(vararg v: Int) = ByteArray(v.size) { v[it].toByte() }

/**
 * The same vectors as components/firefly_dgn/host_test/test_firefly_dgn.c: there, the C
 * encoder must produce these bytes; here, the Kotlin decoder must read back the values
 * the C test started from. [vectorsStillMatchTheCTest] fails if the C vectors change.
 */
class FireflyDgnTest {
    private val near = 0.0015

    companion object {
        /** name in the C test -> bytes. */
        val VECTORS = linkedMapOf(
            "hvac status" to b(0x01, 0x03, 0x04, 0x04, 0x80, 0x44, 0x4A, 0x46),
            "hvac extras" to b(0x02, 0x42, 0x4C, 0x1F, 0x01, 0x80, 0x41, 0x80),
            "hvac cmd" to b(0x00, 0x02, 0x47, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF),
            "pack" to b(0x02, 0x03, 0x57, 0xD0, 0x14, 0x83, 0xFF, 0xFF),
            "pack offline" to b(0x03, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0x7F, 0xFF),
            "pack detail" to b(0x01, 0x4C, 0x08, 0xB8, 0x0B, 0x82, 0x8F, 0xFF),
            "bank a" to b(0x01, 0x32, 0x4C, 0xD2, 0x14, 0xA1, 0x01, 0xFF),
            "bank b" to b(0x01, 0x2E, 0xFB, 0x23, 0x03, 0x8C, 0x75, 0x02),
            "shore line" to b(0x01, 0xBE, 0x04, 0x7B, 0x00, 0xD5, 0x05, 0xC8),
            "pedestal" to b(0x00, 0x01, 0x0B, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF),
            "solar a" to b(0x01, 0x01, 0x02, 0x5C, 0xC0, 0x14, 0xE5, 0x1F),
            "solar b" to b(0x01, 0xB5, 0x01, 0x65, 0x01, 0x8A, 0x75, 0xFF),
            "valve status" to b(0x01, 0x01, 0x0C, 0x01, 0xFF, 0xFF, 0xFF, 0xFF),
            "valve cmd" to b(0x00, 0x01, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF),
            "heartbeat" to b(0x01, 0x02, 0x00, 0xDC, 0x05, 0x7F, 0x00, 0xFF),
        )
    }

    @Test
    fun vectorsStillMatchTheCTest() {
        val f = listOf("../../components", "../components").map { File(it, "firefly_dgn/host_test/test_firefly_dgn.c") }
            .firstOrNull { it.exists() }
        assertNotNull("components/firefly_dgn/host_test/test_firefly_dgn.c not found from ${File(".").absolutePath}", f)
        val text = f!!.readText()
        val re = Regex("""check_bytes\("([^"]+)", b, \(const uint8_t\[\]\)\{([^}]*)\}""")
        val c = re.findAll(text).associate { m ->
            m.groupValues[1] to m.groupValues[2].split(",").map { it.trim().removePrefix("0x").toInt(16).toByte() }.toByteArray()
        }
        assertEquals("vector names", c.keys, VECTORS.keys)
        for ((name, bytes) in VECTORS) assertTrue(name, bytes.contentEquals(c[name]))
    }

    @Test
    fun hvac() {
        val s = FireflyDgn.decodeHvacStatus(VECTORS["hvac status"]!!)!!
        assertEquals(FireflyDgn.HvacStatus(1, true, true, 4, 4, 128, 68, 74, 70), s)
        val cold = VECTORS["hvac status"]!!.copyOf().also { it[1] = 1; it[5] = 0xFB.toByte() }
        val c = FireflyDgn.decodeHvacStatus(cold)!!
        assertEquals(-5, c.insideF)
        assertFalse(c.fresh)
        val na = VECTORS["hvac status"]!!.copyOf().also { it[5] = 0x7F }
        assertNull(FireflyDgn.decodeHvacStatus(na)!!.insideF)
        assertNull(FireflyDgn.decodeHvacStatus(VECTORS["hvac status"]!!.copyOf().also { it[0] = 4 }))
        assertNull(FireflyDgn.decodeHvacStatus(VECTORS["hvac status"]!!.copyOf(7)))

        val x = FireflyDgn.decodeHvacExtras(VECTORS["hvac extras"]!!)!!
        assertEquals(FireflyDgn.HvacExtras(2, 66, 76, 31, 1, 128, 65, 128), x)

        assertEquals(FireflyDgn.HvacCmd(0, 2, 71), FireflyDgn.decodeHvacCmd(VECTORS["hvac cmd"]!!))
        assertTrue(FireflyDgn.encodeHvacCmd(0, 2, 71).contentEquals(VECTORS["hvac cmd"]!!))
        assertNull(FireflyDgn.decodeHvacCmd(b(0x00, 0x09, 0x47, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF)))
        assertNull(FireflyDgn.decodeHvacCmd(b(0xFF, 0x02, 0x47, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF)))
    }

    @Test
    fun battery() {
        val p = FireflyDgn.decodeBattPack(VECTORS["pack"]!!)!!
        assertEquals(2, p.pack); assertTrue(p.online && p.tempsValid); assertEquals(87, p.socPct)
        assertEquals(53.28, p.volts, near); assertEquals(-12.5, p.amps, near)
        val off = FireflyDgn.decodeBattPack(VECTORS["pack offline"]!!)!!
        assertFalse(off.online); assertNull(off.socPct); assertTrue(off.volts.isNaN() && off.amps.isNaN())
        assertNull(FireflyDgn.decodeBattPack(VECTORS["pack"]!!.copyOf().also { it[0] = 0 }))
        assertNull(FireflyDgn.decodeBattPack(VECTORS["pack"]!!.copyOf().also { it[0] = 4 }))
        // Saturated values: 32766 and -32768 are numbers, not "not available".
        assertEquals(3276.6, FireflyDgn.decodeBattPack(b(2, 3, 87, 0xD0, 0x14, 0xFE, 0x7F, 0xFF))!!.amps, near)
        assertEquals(-3276.8, FireflyDgn.decodeBattPack(b(2, 3, 87, 0xD0, 0x14, 0x00, 0x80, 0xFF))!!.amps, near)

        val d = FireflyDgn.decodePackDetail(VECTORS["pack detail"]!!)!!
        assertEquals(212.4, d.residualAh, 0.01); assertEquals(300.0, d.fullAh, 0.01)
        assertEquals(25.0, d.tempMinC, near); assertEquals(31.5, d.tempMaxC, near)
        val t = FireflyDgn.decodePackDetail(b(1, 0x4C, 0x08, 0xB8, 0x0B, 0x83, 0xFF, 0xFF))!!
        assertEquals(25.5, t.tempMinC, near); assertTrue(t.tempMaxC.isNaN())

        val a = FireflyDgn.decodeBankA(VECTORS["bank a"]!!)!!
        assertEquals(3, a.packsConfigured); assertEquals(2, a.packsOnline); assertEquals(76, a.socPct)
        assertEquals(53.30, a.volts, near); assertEquals(41.7, a.amps, near)

        val bb = FireflyDgn.decodeBankB(VECTORS["bank b"]!!)!!
        assertEquals(-1234.0, bb.watts, 0.5); assertEquals(803, bb.minutesLeft)
        assertEquals(30.0, bb.tempHighC, near); assertEquals(18.5, bb.tempLowC, near)
        assertEquals(FireflyDgn.BANK_DISCHARGING, bb.state)
        assertNull(FireflyDgn.decodeBankB(b(1, 0x2E, 0xFB, 0xFF, 0xFF, 0x8C, 0x75, 0))!!.minutesLeft)
        assertNull(FireflyDgn.decodeBankA(VECTORS["bank a"]!!.copyOf().also { it[0] = 0 }))
    }

    @Test
    fun shore() {
        val l = FireflyDgn.decodeShoreLine(VECTORS["shore line"]!!)!!
        assertEquals(1, l.line); assertEquals(121.4, l.volts, 0.01); assertEquals(12.3, l.amps, 0.01)
        assertEquals(1493.0, l.watts, near); assertEquals(60.0, l.hz, 0.01)
        assertNull(FireflyDgn.decodeShoreLine(VECTORS["shore line"]!!.copyOf().also { it[0] = 2 }))
        assertTrue(FireflyDgn.decodeShoreLine(VECTORS["shore line"]!!.copyOf().also { it[7] = -1 })!!.hz.isNaN())
        assertEquals(FireflyDgn.ShorePedestal(1, 11), FireflyDgn.decodeShorePedestal(VECTORS["pedestal"]!!))
    }

    @Test
    fun solar() {
        val a = FireflyDgn.decodeSolarA(VECTORS["solar a"]!!)!!
        assertTrue(a.online); assertEquals(2, a.chargeState); assertEquals(92, a.batterySocPct)
        assertEquals(53.12, a.batteryVolts, near); assertEquals(81.65, a.pvVolts, near)
        val s = FireflyDgn.decodeSolarB(VECTORS["solar b"]!!)!!
        assertEquals(4.37, s.pvAmps, near); assertEquals(357.0, s.pvWatts, near)
        assertEquals(98.0, s.controllerTempF, near); assertEquals(77.0, s.batteryTempF, near)
    }

    @Test
    fun valvesAndHeartbeat() {
        assertEquals(FireflyDgn.ValveStatus(1, FireflyDgn.VALVE_CLOSED, 12, true), FireflyDgn.decodeValveStatus(VECTORS["valve status"]!!))
        // An unknown position reads as unknown, never as open or closed.
        assertEquals(FireflyDgn.VALVE_UNKNOWN, FireflyDgn.decodeValveStatus(b(1, 7, 12, 1, 0xFF, 0xFF, 0xFF, 0xFF))!!.position)
        assertNull(FireflyDgn.decodeValveStatus(b(2, 1, 12, 1, 0xFF, 0xFF, 0xFF, 0xFF)))
        val h = FireflyDgn.decodeHeartbeat(VECTORS["heartbeat"]!!)!!
        assertEquals(1500, h.uptimeMin); assertEquals(0x7F, h.links); assertEquals(2, h.fwMajor)
    }

    @Test
    fun tanks() {
        // rvc_protocol host test frames: black 3/28, grey 19/28 (percent = rel * 100 / res).
        assertEquals(FireflyDgn.Tank(1, 10), FireflyDgn.decodeTank(b(1, 0x03, 0x1C, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF)))
        assertEquals(FireflyDgn.Tank(2, 67), FireflyDgn.decodeTank(b(2, 0x13, 0x1C, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF)))
        assertEquals(FireflyDgn.Tank(0, null), FireflyDgn.decodeTank(b(0, 0xFF, 0x20, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF)))
        assertEquals(FireflyDgn.Tank(0, null), FireflyDgn.decodeTank(b(0, 0x10, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF)))
        assertEquals(100, FireflyDgn.decodeTank(b(0, 40, 32))!!.percent)
        assertNotNull(FireflyDgn.decodeTank(b(0, 1, 2)))
        assertNull(FireflyDgn.decodeTank(b(0, 1)))
    }
}
