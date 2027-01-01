package us.firefly.touch

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import us.firefly.touch.logic.CommandQueue
import us.firefly.touch.protocol.PhoneLink
import us.firefly.touch.protocol.PhoneLink.DimAction

class CommandQueueTest {
    private fun drain(q: CommandQueue) = generateSequence { q.poll() }.map { PhoneLink.decodeCommand(it) }.toList()

    @Test
    fun staleRampRepeatsAreReplaced() {
        val q = CommandQueue()
        q.add(PhoneLink.dimmer(24, DimAction.UP))
        q.add(PhoneLink.dimmer(25, DimAction.UP))
        q.add(PhoneLink.dimmer(24, DimAction.UP))
        q.add(PhoneLink.dimmer(24, DimAction.UP))
        assertEquals(2, q.size)
        q.add(PhoneLink.dimmer(24, DimAction.STOP))
        q.add(PhoneLink.dimmer(24, DimAction.DOWN))   // a new hold after the STOP
        assertEquals(
            listOf(
                PhoneLink.Command.Dimmer(25, DimAction.UP, 0),
                PhoneLink.Command.Dimmer(24, DimAction.STOP, 0),
                PhoneLink.Command.Dimmer(24, DimAction.DOWN, 0),
            ),
            drain(q),
        )
    }

    @Test
    fun fullDropsOldestButNeverAStop() {
        val q = CommandQueue(3)
        q.add(PhoneLink.dimmer(24, DimAction.STOP))
        q.add(PhoneLink.sweep(true))
        q.add(PhoneLink.dimmer(25, DimAction.ON))
        q.add(PhoneLink.dimmer(26, DimAction.OFF))
        assertEquals(
            listOf(
                PhoneLink.Command.Dimmer(24, DimAction.STOP, 0),
                PhoneLink.Command.Dimmer(25, DimAction.ON, 0),
                PhoneLink.Command.Dimmer(26, DimAction.OFF, 0),
            ),
            drain(q),
        )
        repeat(3) { assertTrue(q.add(PhoneLink.dimmer(30 + it, DimAction.STOP))) }
        assertFalse("full of STOPs: refuse, don't drop one", q.add(PhoneLink.sync()))
        assertEquals(3, q.size)
    }
}
