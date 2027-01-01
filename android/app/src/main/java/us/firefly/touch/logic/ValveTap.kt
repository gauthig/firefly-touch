package us.firefly.touch.logic

/**
 * What a tap on a dump valve's button does: a port of main/ui/valve_tap.c (tests mirror
 * main/host_test/test_valve_tap.c). OPEN needs two deliberate taps 0.4-5 s apart, CLOSE
 * one; a valve that is not known to be closed offers CLOSE, the safe direction. The
 * position shown comes only from status, never from the tap.
 *
 * Spec §5.4 puts the real enforcement on the hub (arm token, confirm window). This copy
 * only drives the button, so the app and the panels behave alike.
 */
object ValveTap {
    const val ARM_WINDOW_MS = 5000L
    const val MIN_GAP_MS = 400L
    const val SETTLE_MS = 1000L
    const val REPLY_MS = 10000L
    const val STALE_MS = 60000L

    const val POS_UNKNOWN = 0
    const val POS_CLOSED = 1
    const val POS_OPEN = 2
    const val POS_FAULT = 3     // the node answers and cannot say closed
    const val POS_OFFLINE = 4   // the node has gone silent

    enum class Send { NONE, CLOSE, OPEN }

    enum class View { UNKNOWN, CLOSED, OPEN, ARMED, OPENING, CLOSING, NO_REPLY, FAULT, OFFLINE }

    /** What the valve node last said about one valve. */
    class Seen {
        var seen = false
        var lost = false
        var notClosed = false   // the alarm: set by anything but closed, cleared only by closed
        var pos = POS_UNKNOWN
        var ms = 0L

        fun note(wirePos: Int, now: Long) {
            seen = true
            lost = false
            pos = wirePos
            ms = now
            notClosed = wirePos != POS_CLOSED
        }

        /** Never heard is unknown, not offline: there may be no valve node yet. */
        fun position(now: Long, staleMs: Long = STALE_MS): Int = when {
            lost -> POS_OFFLINE
            !seen -> POS_UNKNOWN
            now - ms > staleMs -> POS_OFFLINE
            pos == POS_CLOSED || pos == POS_OPEN -> pos
            else -> POS_FAULT
        }
    }

    class Button {
        var pos = POS_UNKNOWN
        var armed = false
        var armedMs = 0L
        var waiting = Send.NONE
        var lastSent = Send.NONE
        var sentMs = 0L
        var noReply = false

        val offersOpen: Boolean get() = pos == POS_CLOSED && waiting == Send.NONE

        fun open(now: Long): Send {
            if (pos == POS_OPEN && waiting != Send.CLOSE) {
                armed = false
                return Send.NONE   // already there
            }
            val since = now - armedMs
            if (armed && since < MIN_GAP_MS) return Send.NONE   // same touch, still armed
            if (armed && since <= ARM_WINDOW_MS) {
                armed = false
                return Send.OPEN
            }
            armed = true
            armedMs = now
            noReply = false
            return Send.NONE
        }

        fun close(): Send {
            armed = false
            // A closed valve is not told to close again -- unless an OPEN is on its way.
            if (pos == POS_CLOSED && waiting != Send.OPEN) return Send.NONE
            return Send.CLOSE
        }

        fun press(now: Long): Send {
            if (offersOpen) return open(now)
            if (lastSent == Send.OPEN && now - sentMs < SETTLE_MS) return Send.NONE
            return close()
        }

        fun sent(what: Send, queued: Boolean, now: Long) {
            if (what == Send.NONE) return
            waiting = if (queued) what else Send.NONE
            noReply = !queued
            lastSent = what
            sentMs = now
        }

        fun update(newPos: Int, now: Long) {
            val p = if (newPos > POS_OFFLINE || newPos < 0) POS_UNKNOWN else newPos
            if (p != pos) {
                pos = p         // the first tap was aimed at a valve that has since changed
                armed = false
                noReply = false
            }
            if (armed && now - armedMs > ARM_WINDOW_MS) armed = false
            if (waiting != Send.NONE) {
                val target = if (waiting == Send.OPEN) POS_OPEN else POS_CLOSED
                if (pos == target) {
                    waiting = Send.NONE
                } else if (now - sentMs > REPLY_MS) {
                    waiting = Send.NONE
                    noReply = true
                }
            }
        }

        val view: View
            get() = when {
                armed -> View.ARMED
                waiting != Send.NONE -> if (waiting == Send.OPEN) View.OPENING else View.CLOSING
                noReply -> View.NO_REPLY
                pos == POS_CLOSED -> View.CLOSED
                pos == POS_OPEN -> View.OPEN
                pos == POS_FAULT -> View.FAULT
                pos == POS_OFFLINE -> View.OFFLINE
                else -> View.UNKNOWN
            }
    }
}
