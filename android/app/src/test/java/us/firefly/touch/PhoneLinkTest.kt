package us.firefly.touch

import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import us.firefly.touch.protocol.PhoneLink
import us.firefly.touch.protocol.PhoneLink.Status

private fun hex(s: String) = s.chunked(2).map { it.toInt(16).toByte() }.toByteArray()
private fun bytes(vararg b: Int) = ByteArray(b.size) { b[it].toByte() }

/** The wire format of components/phone_link, byte for byte. */
class PhoneLinkTest {

    @Test
    fun answerMatchesTheHub() {
        // Produced by the C pl_answer() (components/phone_link + espnow_auth's own
        // SHA-256) and by Python's hmac, as tools/phone_test.py computes it.
        assertArrayEquals(
            hex("53ee42a9700d98f647ac34bf11e7f7644a91bb79bc05a705ff9adbc0eec28d77"),
            PhoneLink.answer(ByteArray(32) { 0x5A }, ByteArray(16) { 0x11 }),
        )
        assertArrayEquals(
            hex("f86d168e72b4189e80bcc046b4814c2f908c30fb19c2b2203dcb93f1a13a53c0"),
            PhoneLink.answer(ByteArray(32) { it.toByte() }, ByteArray(16) { (100 + it).toByte() }),
        )
        val msg = PhoneLink.answerMessage(ByteArray(32) { 0x5A }, ByteArray(16) { 0x11 })
        assertEquals(33, msg.size)
        assertEquals(0x03, msg[0].toInt())
    }

    @Test
    fun sessionMessages() {
        assertArrayEquals(bytes(0x01, 1, 1), PhoneLink.hello())
        val s = PhoneLink.setSecret(ByteArray(32) { 7 })
        assertEquals(33, s.size)
        assertEquals(0x02, s[0].toInt())

        val ch = PhoneLink.decodeSession(bytes(0x81, *IntArray(16) { it }))
        assertTrue(ch is PhoneLink.Session.Challenge)
        assertArrayEquals(ByteArray(16) { it.toByte() }, (ch as PhoneLink.Session.Challenge).bytes)
        assertEquals(PhoneLink.Session.Reply(PhoneLink.Result.NEED_SECRET, 2), PhoneLink.decodeSession(bytes(0x82, 2)))
        assertEquals(PhoneLink.Session.Reply(null, 9), PhoneLink.decodeSession(bytes(0x82, 9)))
        assertNull(PhoneLink.decodeSession(bytes(0x81, 1, 2)))         // short challenge
        assertNull(PhoneLink.decodeSession(bytes(0x82, 0, 0)))          // long result
        assertNull(PhoneLink.decodeSession(bytes()))
    }

    @Test
    fun catalog() {
        // pl_encode_catalog for { {26, 27}, inside, "Ceiling diamonds" }, index 2 of 24.
        val m = bytes(0x41, 2, 24, 26, 27, 1, 16) + "Ceiling diamonds".toByteArray()
        assertEquals(Status.Catalog(2, 24, listOf(26, 27), true, "Ceiling diamonds"), PhoneLink.decodeStatus(m))
        assertArrayEquals(m, PhoneLink.encodeCatalog(2, 24, 26, 27, true, "Ceiling diamonds"))
        val single = PhoneLink.decodeStatus(bytes(0x41, 20, 24, 42, 0, 0, 5) + "Porch".toByteArray())
        assertEquals(Status.Catalog(20, 24, listOf(42), false, "Porch"), single)
        // Name length must match the message, and stay within 20.
        assertNull(PhoneLink.decodeStatus(bytes(0x41, 2, 24, 26, 27, 1, 6) + "Porch".toByteArray()))
        assertNull(PhoneLink.decodeStatus(bytes(0x41, 2, 24, 26, 27, 1, 21) + ByteArray(21) { 65 }))
        assertNull(PhoneLink.decodeStatus(bytes(0x41, 24, 24, 26, 0, 1, 1, 65)))   // index past count
        assertNull(PhoneLink.decodeStatus(bytes(0x41, 1, 24, 0, 0, 1, 1, 65)))     // no instance
    }

    @Test
    fun statusMessages() {
        assertEquals(Status.Light(24, 150, true), PhoneLink.decodeStatus(bytes(0x42, 24, 150, 1)))
        assertNull(PhoneLink.decodeStatus(bytes(0x42, 24, 150)))
        val tank = bytes(0x43, 1, 0x03, 0x1C, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF)
        assertEquals(Status.Tank(tank.copyOfRange(1, 9)), PhoneLink.decodeStatus(tank))
        assertNull(PhoneLink.decodeStatus(tank.copyOf(8)))
        // pl_encode_dgn(0xC0, d): type, DGN low byte, the 8 bytes.
        val d = bytes(0x44, 0xC0, 1, 3, 4, 4, 0x80, 0x44, 0x4A, 0x46)
        val dgn = PhoneLink.decodeStatus(d) as Status.Dgn
        assertEquals(0x0FFC0, dgn.dgn)
        assertNull(PhoneLink.decodeStatus(bytes(0x44, 0xBF, 1, 2, 3, 4, 5, 6, 7, 8)))   // outside our block
        val link = PhoneLink.decodeStatus(bytes(0x45, 0x03, 2, 17, 20)) as Status.Link
        assertTrue(link.g6 && link.gateway && !link.updates)
        assertEquals(2, link.major); assertEquals(17, link.minor); assertEquals(20, link.dbm)
        assertNull(PhoneLink.decodeStatus(bytes(0x7F)))
        assertNull(PhoneLink.decodeStatus(bytes()))
    }

    @Test
    fun commandsAreWhatPhoneTestSends() {
        // tools/phone_test.py: bytes([CMD_DIMMER, inst, DIM[what], level])
        assertArrayEquals(bytes(0x21, 24, 1, 0), PhoneLink.dimmer(24, PhoneLink.DimAction.ON))
        assertArrayEquals(bytes(0x21, 24, 0, 100), PhoneLink.dimmer(24, PhoneLink.DimAction.SET, 100))
        assertArrayEquals(bytes(0x22, 1), PhoneLink.sweep(true))
        // --climate 0 cool=72: [CMD_HVAC, zone, op, arg] + FF x5
        assertArrayEquals(bytes(0x23, 0, 1, 72, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF), PhoneLink.hvac(0, 1, 72))
        assertArrayEquals(bytes(0x25, 20), PhoneLink.power(20))
        assertArrayEquals(bytes(0x26), PhoneLink.sync())
        // pl_encode_time: u32 LE, i16 LE.
        assertArrayEquals(bytes(0x24, 0x78, 0x56, 0x34, 0x12, 0x88, 0xFE), PhoneLink.time(0x12345678, -376))
    }

    @Test
    fun commandDecoderKeepsTheHubsRules() {
        assertEquals(PhoneLink.Command.Dimmer(24, PhoneLink.DimAction.STOP, 0), PhoneLink.decodeCommand(bytes(0x21, 24, 5, 0)))
        assertNull(PhoneLink.decodeCommand(bytes(0x21, 0, 1, 0)))     // instance 0
        assertNull(PhoneLink.decodeCommand(bytes(0x21, 24, 6, 0)))    // unknown action
        assertNull(PhoneLink.decodeCommand(bytes(0x21, 24, 0, 201)))  // level past 100 %
        assertNull(PhoneLink.decodeCommand(bytes(0x22, 2)))
        assertNull(PhoneLink.decodeCommand(bytes(0x25, 10)))          // not a power step
        assertNull(PhoneLink.decodeCommand(bytes(0x23, 4, 1, 72, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF)))   // zone 4
        assertNull(PhoneLink.decodeCommand(bytes(0x23, 0, 9, 72, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF)))   // op 9
        assertEquals(PhoneLink.Command.Time(0x12345678, -376), PhoneLink.decodeCommand(PhoneLink.time(0x12345678, -376)))
        assertNull(PhoneLink.decodeCommand(bytes(0x24, 0, 0, 0, 0, 0x60, 0x03)))   // +864 min: past +14 h
        assertEquals(PhoneLink.Command.Sync, PhoneLink.decodeCommand(bytes(0x26)))
        assertNull(PhoneLink.decodeCommand(bytes(0x26, 0)))
    }
}
