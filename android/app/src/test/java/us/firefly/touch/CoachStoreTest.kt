package us.firefly.touch

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import us.firefly.touch.logic.CoachState
import us.firefly.touch.logic.CoachStore
import us.firefly.touch.logic.LightView
import us.firefly.touch.protocol.FireflyDgn
import us.firefly.touch.protocol.PhoneLink

private fun b(vararg v: Int) = ByteArray(v.size) { v[it].toByte() }

/** The coach model: status in, "--" whenever the data cannot be believed. */
class CoachStoreTest {
    private val both = PhoneLink.LINK_G6 or PhoneLink.LINK_GATEWAY

    private fun store(flags: Int = both): CoachStore {
        val s = CoachStore()
        s.connected()
        s.apply(PhoneLink.encodeLink(flags, 2, 17, 9), 0)
        s.apply(PhoneLink.encodeCatalog(0, 3, 26, 27, true, "Ceiling diamonds"), 0)
        s.apply(PhoneLink.encodeCatalog(1, 3, 33, 0, true, "Dinette"), 0)
        s.apply(PhoneLink.encodeCatalog(2, 3, 42, 0, false, "Porch"), 0)
        return s
    }

    @Test
    fun lightsComeOnlyFromStatus() {
        val s = store()
        val ceiling = s.state.catalog[0]
        assertEquals(3, s.state.catalog.size)
        assertNull(s.state.light(ceiling, 100))           // nothing heard yet: "--"
        assertNull(s.state.insideOn(100))
        s.apply(PhoneLink.encodeLight(27, 120, true), 100)
        s.apply(PhoneLink.encodeLight(26, 0, false), 100)
        // Two instances: on if either is, shown at the higher level.
        assertEquals(LightView(true, 60), s.state.light(ceiling, 200))
        assertEquals(1, s.state.insideOn(200))
        s.apply(PhoneLink.encodeLight(42, 200, true), 200)   // outside lights never count
        assertEquals(1, s.state.insideOn(300))
    }

    @Test
    fun noG6OrNoLinkMeansDashes() {
        val s = store(PhoneLink.LINK_GATEWAY)
        s.apply(PhoneLink.encodeLight(33, 200, true), 0)
        s.apply(PhoneLink.encodeTank(b(2, 0x13, 0x1C, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF)), 0)
        assertNull(s.state.light(s.state.catalog[1], 100))
        assertNull(s.state.tank(FireflyDgn.TANK_GREY, 100))
        s.apply(PhoneLink.encodeLink(both, 2, 17, 9), 100)
        assertEquals(67, s.state.tank(FireflyDgn.TANK_GREY, 200))
        assertNotNull(s.state.light(s.state.catalog[1], 200))
        // The link report stops: after 15 s everything reads "--".
        assertNull(s.state.tank(FireflyDgn.TANK_GREY, 100 + CoachState.LINK_STALE_MS))
        // And a lost connection is "--" at once.
        s.disconnected()
        assertNull(s.state.tank(FireflyDgn.TANK_GREY, 300))
    }

    @Test
    fun aNewConnectionForgetsTheOldOne() {
        val s = store()
        s.apply(PhoneLink.encodeLight(33, 200, true), 0)
        s.connected()
        assertTrue(s.state.catalog.isEmpty())
        assertTrue(s.state.lights.isEmpty())
        assertNull(s.state.link)
    }

    @Test
    fun gatewayReadingsNeedTheGatewayAndGoStale() {
        val s = store(PhoneLink.LINK_G6)
        val bank = FireflyDgnTest.VECTORS["bank a"]!!
        s.apply(PhoneLink.encodeDgn(FireflyDgn.BANK_A, bank), 0)
        assertNull(s.state.bankA(10))                      // gateway not heard
        s.apply(PhoneLink.encodeLink(both, 2, 17, 9), 10)
        assertEquals(76, s.state.bankA(20)!!.socPct)
        s.apply(PhoneLink.encodeLink(both, 2, 17, 9), CoachState.READING_STALE_MS)
        assertNull(s.state.bankA(CoachState.READING_STALE_MS))   // reading itself is 30 s old
    }

    @Test
    fun packsMustMatchTheirDgn() {
        val s = store()
        val pack2 = FireflyDgnTest.VECTORS["pack"]!!
        s.apply(PhoneLink.encodeDgn(FireflyDgn.BATT_PACK1, pack2), 0)   // pack 2 on pack 1's DGN
        assertTrue(s.state.packs.isEmpty())
        s.apply(PhoneLink.encodeDgn(FireflyDgn.BATT_PACK2, pack2), 0)
        assertEquals(87, s.state.pack(2, 10)!!.socPct)
        s.apply(PhoneLink.encodeDgn(FireflyDgn.BATT_PACK3, FireflyDgnTest.VECTORS["pack offline"]!!), 0)
        assertNull(s.state.pack(3, 10))
    }

    @Test
    fun climateNeedsAFreshZone() {
        val s = store()
        s.apply(PhoneLink.encodeDgn(FireflyDgn.HVAC_STATUS, FireflyDgnTest.VECTORS["hvac status"]!!), 0)
        assertEquals(68, s.state.hvacZone(1, 10)!!.insideF)
        s.apply(PhoneLink.encodeDgn(FireflyDgn.HVAC_STATUS, b(1, 1, 4, 4, 0x80, 0x44, 0x4A, 0x46)), 20)   // present, not fresh
        assertNull(s.state.hvacZone(1, 30))
    }

    @Test
    fun aThirtyAmpPedestalHidesLineTwo() {
        val s = store()
        s.apply(PhoneLink.encodeDgn(FireflyDgn.SHORE_LINE, b(0, 0xBE, 0x04, 0x7B, 0x00, 0xD5, 0x05, 0xC8)), 0)
        s.apply(PhoneLink.encodeDgn(FireflyDgn.SHORE_LINE, FireflyDgnTest.VECTORS["shore line"]!!), 0)
        assertEquals(2, s.state.shoreLines(10).size)
        s.apply(PhoneLink.encodeDgn(FireflyDgn.SHORE_PEDESTAL, FireflyDgnTest.VECTORS["pedestal"]!!), 0)
        assertEquals(listOf(0), s.state.shoreLines(10).map { it.line })
    }

    @Test
    fun junkIsIgnored() {
        val s = store()
        val before = s.state
        assertFalse(s.apply(b(0x42, 1, 2), 0))
        assertFalse(s.apply(b(0x99), 0))
        s.apply(PhoneLink.encodeDgn(FireflyDgn.VALVE_STATUS, b(5, 1, 0, 1, 0xFF, 0xFF, 0xFF, 0xFF)), 0)   // valve 5
        assertEquals(before, s.state)
    }
}
