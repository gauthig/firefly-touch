package us.firefly.touch

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import us.firefly.touch.logic.ValveTap
import us.firefly.touch.logic.ValveTap.POS_CLOSED
import us.firefly.touch.logic.ValveTap.POS_FAULT
import us.firefly.touch.logic.ValveTap.POS_OFFLINE
import us.firefly.touch.logic.ValveTap.POS_OPEN
import us.firefly.touch.logic.ValveTap.POS_UNKNOWN
import us.firefly.touch.logic.ValveTap.Send
import us.firefly.touch.logic.ValveTap.View

/**
 * Mirrors main/host_test/test_valve_tap.c: one touch must never open a dump valve.
 * (The 32-bit millisecond wrap cases do not apply: the app's clock is a 64-bit Long.)
 */
class ValveTapTest {
    private fun at(pos: Int) = ValveTap.Button().also { it.update(pos, 0) }

    @Test
    fun openNeedsTwoTaps() {
        for (pos in listOf(POS_UNKNOWN, POS_CLOSED)) {
            val v = at(pos)
            assertEquals(Send.NONE, v.open(1000))
            assertEquals(View.ARMED, v.view)
            assertEquals(Send.OPEN, v.open(2000))
            v.sent(Send.OPEN, true, 2000)
            assertEquals(View.OPENING, v.view)
            assertEquals(Send.NONE, v.open(3000))       // a third tap starts over
        }
    }

    @Test
    fun bounceAndWindow() {
        var v = at(POS_CLOSED)
        v.open(1000)
        assertEquals(Send.NONE, v.open(1000 + ValveTap.MIN_GAP_MS - 1))
        assertEquals(View.ARMED, v.view)
        assertEquals(Send.OPEN, v.open(1000 + ValveTap.MIN_GAP_MS))

        v = at(POS_CLOSED); v.open(1000)
        assertEquals(Send.OPEN, v.open(1000 + ValveTap.ARM_WINDOW_MS))
        v = at(POS_CLOSED); v.open(1000)
        assertEquals(Send.NONE, v.open(1001 + ValveTap.ARM_WINDOW_MS))

        v = at(POS_CLOSED); v.open(1000)
        v.update(POS_CLOSED, 1001 + ValveTap.ARM_WINDOW_MS)
        assertEquals(View.CLOSED, v.view)
    }

    @Test
    fun armDropped() {
        for (next in listOf(POS_UNKNOWN, POS_OPEN)) {
            val v = at(POS_CLOSED)
            v.open(1000)
            v.update(next, 1500)
            assertEquals(Send.NONE, v.open(2000))
        }
        val v = at(POS_CLOSED)
        v.open(1000)
        assertEquals(Send.NONE, v.close())
        assertEquals(Send.NONE, v.open(2000))
    }

    @Test
    fun closeAndRepeats() {
        var v = at(POS_OPEN)
        assertEquals(Send.NONE, v.open(1000))
        assertEquals(View.OPEN, v.view)
        assertEquals(Send.CLOSE, v.close())
        v = at(POS_UNKNOWN)
        assertEquals(Send.CLOSE, v.close())
        v = at(POS_CLOSED)
        assertEquals(Send.NONE, v.close())
        v.open(1000)
        v.sent(v.open(2000), true, 2000)
        assertEquals(Send.CLOSE, v.close())
    }

    @Test
    fun reply() {
        var v = at(POS_CLOSED)
        v.sent(Send.OPEN, true, 1000)
        v.update(POS_OPEN, 2000)
        assertEquals(View.OPEN, v.view)

        v = at(POS_UNKNOWN)
        v.sent(Send.OPEN, true, 1000)
        v.update(POS_UNKNOWN, 1000 + ValveTap.REPLY_MS)
        assertEquals(View.OPENING, v.view)
        v.update(POS_UNKNOWN, 1001 + ValveTap.REPLY_MS)
        assertEquals(View.NO_REPLY, v.view)
        v.update(POS_CLOSED, 60000)
        assertEquals(View.CLOSED, v.view)

        v = at(POS_OPEN)
        v.sent(Send.CLOSE, false, 1000)
        assertEquals(View.NO_REPLY, v.view)

        assertEquals(View.UNKNOWN, at(99).view)
    }

    @Test
    fun oneButton() {
        var v = at(POS_CLOSED)
        assertTrue(v.offersOpen)
        assertEquals(Send.NONE, v.press(1000))
        assertEquals(Send.OPEN, v.press(2000))
        v.sent(Send.OPEN, true, 2000)
        assertFalse(v.offersOpen)
        assertEquals(Send.NONE, v.press(2300))        // stray third tap
        v.update(POS_OPEN, 2500)
        assertEquals(Send.NONE, v.press(2900))
        assertEquals(Send.CLOSE, v.press(3000))
        v.sent(Send.CLOSE, true, 3000)
        v.update(POS_CLOSED, 4000)
        assertTrue(v.offersOpen)

        v = at(POS_UNKNOWN)
        for (t in 1000L until 5000L step 500) assertEquals(Send.CLOSE, v.press(t))

        v = at(POS_CLOSED)
        v.sent(Send.OPEN, true, 1000)
        v.update(POS_CLOSED, 1001 + ValveTap.REPLY_MS)
        assertEquals(View.NO_REPLY, v.view)
        assertTrue(v.offersOpen)
    }

    @Test
    fun seen() {
        val stale = 60000L
        val s = ValveTap.Seen()
        assertEquals(POS_UNKNOWN, s.position(1000, stale))
        assertEquals(POS_UNKNOWN, s.position(60001, stale))
        s.lost = true
        assertEquals(POS_OFFLINE, s.position(60001, stale))
        assertFalse(s.notClosed)

        s.note(POS_CLOSED, 100000)
        assertEquals(POS_CLOSED, s.position(160000, stale)); assertFalse(s.notClosed)
        assertEquals(POS_OFFLINE, s.position(160001, stale)); assertFalse(s.notClosed)

        s.note(POS_OPEN, 200000)
        assertEquals(POS_OFFLINE, s.position(300000, stale)); assertTrue(s.notClosed)
        s.note(POS_UNKNOWN, 300000)
        assertEquals(POS_FAULT, s.position(300000, stale)); assertTrue(s.notClosed)
        s.note(POS_CLOSED, 400000)
        assertFalse(s.notClosed)

        for (p in listOf(POS_FAULT, POS_OFFLINE)) {
            val v = at(p)
            assertEquals(if (p == POS_FAULT) View.FAULT else View.OFFLINE, v.view)
            assertFalse(v.offersOpen)
            assertEquals(Send.CLOSE, v.press(5000))
        }
    }
}
