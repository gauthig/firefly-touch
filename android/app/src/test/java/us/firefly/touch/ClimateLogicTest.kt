package us.firefly.touch

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import us.firefly.touch.logic.ClimateLogic
import us.firefly.touch.logic.ClimateLogic.Reading
import us.firefly.touch.protocol.FireflyDgn.MODE_AUTO
import us.firefly.touch.protocol.FireflyDgn.MODE_COOL
import us.firefly.touch.protocol.FireflyDgn.MODE_HEAT
import us.firefly.touch.protocol.FireflyDgn.MODE_OFF
import us.firefly.touch.protocol.FireflyDgn.OP_COOL_SP
import us.firefly.touch.protocol.FireflyDgn.OP_HEAT_SP
import us.firefly.touch.protocol.FireflyDgn.OP_MODE

/** Mirrors main/host_test/test_climate_logic.c case by case. */
class ClimateLogicTest {
    private data class Sent(val zone: Int, val op: Int, val arg: Int)

    private val sent = mutableListOf<Sent>()
    private val st = mutableListOf<Reading?>(
        Reading(MODE_COOL, 74, 68), Reading(MODE_HEAT, 74, 68), Reading(MODE_AUTO, 74, 68),
    )

    private fun fresh(): ClimateLogic {
        val c = ClimateLogic { z, op, arg -> sent += Sent(z, op, arg) }
        c.status(st, 0)
        return c
    }

    @Test
    fun tapsAreBatchedThenConfirmed() {
        val c = fresh()
        c.bump(0, 1, 1000)
        c.bump(0, 1, 1300)
        c.tick(1900)
        assertEquals(0, sent.size)                      // 600 ms after the last tap
        assertEquals(76, c.zones[0].shownSetpoint)
        assertTrue(c.zones[0].pending)
        c.tick(1950)
        assertEquals(listOf(Sent(0, OP_COOL_SP, 76)), sent)
        c.status(st, 3000)                              // still the old value
        assertTrue(c.zones[0].pending)
        st[0] = st[0]!!.copy(coolSp = 76)
        c.status(st, 4000)
        assertFalse(c.zones[0].pending)
        c.tick(20000)
        assertEquals(1, sent.size)
    }

    @Test
    fun upThenDownInsideTheDebounceStillSends() {
        val c = fresh()
        c.bump(1, 1, 100)
        c.bump(1, -1, 200)
        c.status(st, 300)
        assertTrue(c.zones[1].pending)
        c.tick(900)
        assertEquals(listOf(Sent(1, OP_HEAT_SP, 68)), sent)
    }

    @Test
    fun unconfirmedIsResentThenDropped() {
        val c = fresh()
        c.pickMode(1, MODE_OFF, 1000)
        assertEquals(listOf(Sent(1, OP_MODE, MODE_OFF)), sent)
        assertEquals(MODE_OFF, c.zones[1].shownMode)
        c.tick(5999)
        assertEquals(1, sent.size)
        c.tick(6000)
        assertEquals(2, sent.size)
        c.status(st, 26001)
        assertEquals(MODE_HEAT, c.zones[1].shownMode)
        assertFalse(c.zones[1].pending)
        c.tick(40000)
        assertEquals(2, sent.size)
    }

    @Test
    fun lostThermostatIgnoresTaps() {
        val c = fresh()
        c.status(listOf(null, null, null), 100)
        assertFalse(c.anyValid())
        assertFalse(c.allIn(MODE_COOL))
        c.pickModeAll(MODE_COOL, 200)
        c.bump(0, 1, 200)
        c.tick(5000)
        assertEquals(0, sent.size)
    }

    @Test
    fun allAndMissingZone() {
        val c = fresh()
        st[2] = null
        c.status(st, 50)
        c.pickModeAll(MODE_COOL, 100)
        assertEquals(2, sent.size)                      // only the zones that exist
        assertTrue(c.allIn(MODE_COOL))
        c.pickMode(7, MODE_COOL, 100)
        assertEquals(2, sent.size)
    }

    @Test
    fun noSetPointAndLimits() {
        val c = fresh()
        assertNull(c.zones[2].shownSetpoint)            // AUTO, set elsewhere
        c.bump(2, 1, 100)
        assertFalse(c.zones[2].pending)
        repeat(60) {
            c.bump(0, 1, 100)
            c.bump(1, -1, 100)
        }
        assertEquals(ClimateLogic.SP_MAX_F, c.zones[0].shownSetpoint)
        assertEquals(ClimateLogic.SP_MIN_F, c.zones[1].shownSetpoint)
        // Changing mode drops the unsent set point of the old one.
        c.pickMode(0, MODE_HEAT, 200)
        assertEquals(68, c.zones[0].shownSetpoint)
        sent.clear()
        c.tick(900)
        assertEquals(1, sent.size)
        assertEquals(1, sent[0].zone)
    }
}
