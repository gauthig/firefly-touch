package us.firefly.touch.logic

import us.firefly.touch.protocol.PhoneLink

/**
 * Commands waiting for the one GATT write slot. Bounded, so a slow link cannot build up
 * a backlog that runs lights long after the finger has left the screen:
 *
 *  - a new RAMP UP/DOWN repeat replaces any still-queued repeat for the same light;
 *  - when full, the oldest command that is not a STOP is dropped;
 *  - a STOP is never dropped (it is what ends a ramp).
 *
 * Not thread-safe: the caller holds a lock.
 */
class CommandQueue(private val capacity: Int = 32) {
    private val q = ArrayDeque<ByteArray>()

    val size: Int get() = q.size

    /** False only if the queue is full of STOPs. */
    fun add(cmd: ByteArray): Boolean {
        if (isRamp(cmd)) q.removeAll { isRamp(it) && it[1] == cmd[1] }
        if (q.size >= capacity) {
            val i = q.indexOfFirst { !isStop(it) }
            if (i < 0) return false
            q.removeAt(i)
        }
        q.addLast(cmd)
        return true
    }

    fun poll(): ByteArray? = q.removeFirstOrNull()

    fun clear() = q.clear()

    companion object {
        private fun isDimmer(c: ByteArray) = c.size == 4 && c[0].toInt() == PhoneLink.CMD_DIMMER

        fun isRamp(c: ByteArray) = isDimmer(c) &&
            (c[2].toInt() == PhoneLink.DimAction.UP.code || c[2].toInt() == PhoneLink.DimAction.DOWN.code)

        fun isStop(c: ByteArray) = isDimmer(c) && c[2].toInt() == PhoneLink.DimAction.STOP.code
    }
}
