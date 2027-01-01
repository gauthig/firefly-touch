package us.firefly.touch

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import us.firefly.touch.ble.LinkState
import us.firefly.touch.logic.CoachControl
import us.firefly.touch.logic.LightDef
import us.firefly.touch.protocol.FireflyDgn
import us.firefly.touch.protocol.PhoneLink
import us.firefly.touch.protocol.PhoneLink.DimAction

/** The rules behind the screen, driven with a fake clock. */
class CoachControlTest {
    private val sent = mutableListOf<ByteArray>()
    private var linkUp = true
    private val c = CoachControl { sent += it; linkUp }

    private val entry = LightDef(0, listOf(24), true, "Entry")
    private val diamonds = LightDef(1, listOf(26, 27), true, "Ceiling diamonds")

    private fun dims() = sent.mapNotNull { PhoneLink.decodeCommand(it) as? PhoneLink.Command.Dimmer }
    private fun actions() = dims().map { it.instance to it.action }

    private fun link(now: Long, gw: Boolean = true) =
        c.status(PhoneLink.encodeLink(PhoneLink.LINK_G6 or (if (gw) PhoneLink.LINK_GATEWAY else 0), 2, 17, 9), now)

    private fun valve(v: Int, pos: Int, now: Long) =
        c.status(PhoneLink.encodeDgn(FireflyDgn.VALVE_STATUS, byteArrayOf(v.toByte(), pos.toByte(), 3, 1, -1, -1, -1, -1)), now)

    /** Signed in at [now], with both lights reported (entry off, diamonds at 50 %). */
    private fun connected(now: Long = 0) {
        c.signedIn(now)
        link(now)
        c.status(PhoneLink.encodeCatalog(0, 2, 24, 0, true, "Entry"), now)
        c.status(PhoneLink.encodeCatalog(1, 2, 26, 27, true, "Ceiling diamonds"), now)
        c.status(PhoneLink.encodeLight(24, 0, false), now)
        c.status(PhoneLink.encodeLight(26, 100, true), now)
        c.status(PhoneLink.encodeLight(27, 100, true), now)
    }

    private fun tickTo(from: Long, to: Long, step: Long = 50) {
        var t = from
        while (t <= to) {
            c.tick(t)
            t += step
        }
    }

    @Test
    fun rampIsCappedAtTenSeconds() {
        connected()
        assertTrue(c.holdStart(entry, 0))
        assertEquals(24 to DimAction.UP, actions().single())   // off: always brighten
        tickTo(50, 9_950)
        val repeats = actions().count { it.second == DimAction.UP }
        assertTrue("repeats every 250 ms: $repeats", repeats in 39..41)
        assertFalse(actions().any { it.second == DimAction.STOP })
        assertEquals(0, c.rampingIndex)

        c.tick(10_000)                                          // nobody lifted a finger
        assertEquals(24 to DimAction.STOP, actions().last())
        assertNull(c.rampingIndex)
        val n = sent.size
        tickTo(10_050, 20_000)
        assertEquals("nothing after the cap", n, sent.size)

        c.holdEnd(entry)                                        // the late lift: no second STOP
        assertEquals(n, sent.size)
    }

    @Test
    fun oneRampAtATimeAndStopIsAlwaysSent() {
        connected()
        c.holdStart(diamonds, 0)
        c.holdStart(entry, 100)                                 // a second finger
        assertEquals(
            listOf(26 to DimAction.UP, 26 to DimAction.STOP, 24 to DimAction.UP),
            actions(),
        )
        assertEquals(0, c.rampingIndex)

        // A tap on the light that is ramping stops it first, then toggles.
        c.tapLight(entry, 200)
        assertEquals(listOf(24 to DimAction.STOP, 24 to DimAction.ON), actions().takeLast(2))

        // The STOP goes out even when the link refuses it (it is not skipped).
        c.holdStart(entry, 300)
        linkUp = false
        c.holdEnd(entry)
        assertEquals(24 to DimAction.STOP, actions().last())
    }

    @Test
    fun directionAlternatesPerHold() {
        connected()
        c.holdStart(diamonds, 0)
        c.holdEnd(diamonds)
        c.holdStart(diamonds, 1000)
        c.holdEnd(diamonds)
        assertEquals(listOf(DimAction.UP, DimAction.STOP, DimAction.DOWN, DimAction.STOP), actions().map { it.second })
    }

    @Test
    fun unknownLightSendsNothing() {
        c.signedIn(0)
        link(0)
        assertFalse(c.tapLight(entry, 0))
        assertFalse(c.holdStart(entry, 0))
        assertTrue(sent.isEmpty())
    }

    @Test
    fun tapResendsOnceThenShowsNoAnswer() {
        connected()
        c.tapLight(entry, 0)
        assertEquals(CoachControl.Cmd.WAITING, c.lightCmd(0, 0))
        tickTo(0, 800)
        assertEquals(1, sent.size)
        c.tick(850)
        assertEquals("one resend after 800 ms", listOf(DimAction.ON, DimAction.ON), actions().map { it.second })
        c.tick(1650)
        assertEquals(CoachControl.Cmd.NO_ANSWER, c.lightCmd(0, 1650))
        assertEquals(CoachControl.Cmd.NONE, c.lightCmd(0, 1650 + 3000))
        assertEquals(2, sent.size)

        // A confirming status clears the wait.
        c.tapLight(entry, 5000)
        c.status(PhoneLink.encodeLight(24, 200, true), 5100)
        c.tick(5100)
        assertEquals(CoachControl.Cmd.NONE, c.lightCmd(0, 5100))

        // A write the transport reports failed shows "No answer" at once.
        c.tapLight(entry, 6000)
        c.commandFailed(PhoneLink.dimmer(24, DimAction.OFF), 6010)
        assertEquals(CoachControl.Cmd.NO_ANSWER, c.lightCmd(0, 6010))
    }

    @Test
    fun openValveStaysInTheHeaderWhenTheGatewayGoesQuiet() {
        connected()
        valve(0, FireflyDgn.VALVE_OPEN, 0)
        assertEquals("GREY VALVE OPEN", c.alert(LinkState.Ready, 0).text)

        // The gateway's heartbeat stops: the hub says so in its link report...
        link(5_000, gw = false)
        assertEquals("GREY VALVE OPEN", c.alert(LinkState.Ready, 5_000).text)
        val v = c.valves(5_000)[0]
        assertTrue(v.notClosed)
        assertTrue(v.stale)

        // ...and then the link reports stop too, and the link drops and comes back.
        assertEquals("GREY VALVE OPEN", c.alert(LinkState.Ready, 60_000).text)
        c.linkDown()
        assertEquals("GREY VALVE OPEN", c.alert(LinkState.Waiting(3), 61_000).text)
        c.signedIn(70_000)
        link(70_000)
        assertEquals("GREY VALVE OPEN", c.alert(LinkState.Ready, 70_000).text)

        // Only a closed reading clears it.
        valve(0, FireflyDgn.VALVE_CLOSED, 71_000)
        assertFalse(c.valves(71_000)[0].notClosed)
        assertFalse(c.alert(LinkState.Ready, 71_000).text.contains("VALVE"))
    }

    @Test
    fun valveOpenOutranksNoConnection() {
        connected()
        valve(1, FireflyDgn.VALVE_OPEN, 0)
        c.linkDown()
        assertEquals("BLACK VALVE OPEN", c.alert(LinkState.Waiting(5), 1000).text)
        valve(0, FireflyDgn.VALVE_OPEN, 0)
    }

    @Test
    fun connectingThenNoConnection() {
        assertEquals("CONNECTING…", c.alert(LinkState.Connecting(1), 0).text)
        assertEquals("NO CONNECTION", c.alert(LinkState.Connecting(2, afterLoss = true), 0).text)
        assertEquals("NO CONNECTION", c.alert(LinkState.Waiting(4), 0).text)
        assertEquals(CoachControl.Level.WARN, c.alert(LinkState.Waiting(4), 0).level)

        c.signedIn(0)
        assertEquals("signed in, first LINK not due yet", "CONNECTING…", c.alert(LinkState.Ready, 1000).text)
        assertEquals("NO CONNECTION", c.alert(LinkState.Ready, 16_000).text)
        link(16_000)
        assertEquals(CoachControl.Phase.READY, c.phase(LinkState.Ready, 16_000))
        c.status(PhoneLink.encodeLink(PhoneLink.LINK_GATEWAY, 2, 17, 9), 17_000)
        assertEquals("Connected, but the coach system isn't answering", c.reason(LinkState.Ready, 17_000))
        assertEquals("Connected, but no news from the coach for 15 s", c.reason(LinkState.Ready, 32_000))
        assertEquals("Phone can't reach the coach (Bluetooth), trying again in 3 s", c.reason(LinkState.Waiting(3), 0))
    }

    @Test
    fun tankWarningsFollowThePanels() {
        connected()
        // SeeLevel instances: 0 fresh, 1 black, 2 grey. 25/28 = 89 %.
        c.status(PhoneLink.encodeTank(byteArrayOf(1, 25, 28, -1, -1, -1, -1, -1)), 0)
        c.status(PhoneLink.encodeTank(byteArrayOf(2, 23, 28, -1, -1, -1, -1, -1)), 0)
        val a = c.alert(LinkState.Ready, 0)
        assertEquals("Black 89%", a.text)
        assertEquals(CoachControl.Level.ERR, a.level)
        assertTrue(a.blink)
        c.status(PhoneLink.encodeTank(byteArrayOf(1, 22, 28, -1, -1, -1, -1, -1)), 0)   // 78 %
        val b = c.alert(LinkState.Ready, 0)
        assertEquals("Grey 82%", b.text)
        assertEquals(CoachControl.Level.WARN, b.level)
    }

    @Test
    fun resetForgetsEverythingAndStopsTheRamp() {
        connected()
        valve(0, FireflyDgn.VALVE_OPEN, 0)
        c.climate.status(listOf(null, null, null), 0)
        c.status(
            PhoneLink.encodeDgn(FireflyDgn.HVAC_STATUS, byteArrayOf(0, 3, 2, 2, 0x80.toByte(), 70, 74, 68)), 0,
        )
        c.climate.bump(0, 1, 0)
        assertTrue(c.climate.zones[0].pending)
        c.tapLight(diamonds, 0)
        c.holdStart(entry, 10)
        sent.clear()

        c.reset(demo = true)

        assertEquals(24 to DimAction.STOP, actions().single())
        assertNull(c.rampingIndex)
        assertEquals(CoachControl.Cmd.NONE, c.lightCmd(1, 20))
        assertFalse(c.climate.zones[0].pending)
        assertFalse(c.climate.zones[0].valid)
        assertFalse(c.valves(20).any { it.notClosed })
        assertTrue(c.store.state.demo)
        assertTrue(c.store.state.catalog.isEmpty())
        val n = sent.size
        tickTo(20, 10_000)
        assertEquals("nothing pending resends after a reset", n, sent.size)
    }
}
