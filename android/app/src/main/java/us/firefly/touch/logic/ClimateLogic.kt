package us.firefly.touch.logic

import us.firefly.touch.protocol.FireflyDgn

/**
 * What a thermostat tap does: a port of main/ui/climate_logic.c (tests mirror
 * main/host_test/test_climate_logic.c).
 *
 * The thermostat gives no acknowledgement, so a change shows as pending (amber)
 * until a status carries it. It is re-sent every [RESEND_MS] meanwhile and forgotten
 * after [PENDING_MS], when the display goes back to what the thermostat reports.
 * Set-point taps collect for [DEBOUNCE_MS] and go out as one command. Every command
 * is an absolute "set X to Y", so repeating one is harmless.
 *
 * Time is any monotonic millisecond clock (SystemClock.elapsedRealtime in the app).
 */
class ClimateLogic(private val send: (zone: Int, op: Int, arg: Int) -> Unit) {

    /** What the thermostat last reported for one zone. */
    data class Reading(val mode: Int, val coolSp: Int, val heatSp: Int, val insideF: Int? = null, val currentMode: Int = 0)

    class Zone {
        var last = Reading(FireflyDgn.MODE_OFF, 0, 0)
        var valid = false

        var modePending = false
        var mode = 0
        var modeMs = 0L
        var modeSentMs = 0L

        var spPending = false
        var spSent = false
        var sp = 0
        var spMs = 0L
        var spSentMs = 0L

        /** The mode to show: the pending one if there is one. */
        val shownMode: Int get() = if (modePending) mode else last.mode

        /** The set point to show, null if the shown mode has none. */
        val shownSetpoint: Int?
            get() = when (spField(shownMode)) {
                SpField.NONE -> null
                else -> if (spPending) sp else reported(spField(shownMode))
            }

        val pending: Boolean get() = modePending || spPending

        internal fun reported(f: SpField) = if (f == SpField.COOL) last.coolSp else last.heatSp
    }

    internal enum class SpField { NONE, COOL, HEAT }

    val zones = List(ZONES) { Zone() }

    /** A fresh reading per zone; null = that zone is missing or not being heard. */
    fun status(readings: List<Reading?>, now: Long) {
        for (i in 0 until ZONES) {
            val z = zones[i]
            val r = readings.getOrNull(i)
            z.valid = r != null
            if (r != null) z.last = r
            if (z.modePending && ((z.valid && z.last.mode == z.mode) || now - z.modeMs > PENDING_MS)) {
                z.modePending = false
            }
            if (z.spPending) {
                val f = spField(z.shownMode)
                // A set point still inside its debounce has not been sent, so a
                // status that happens to match it confirms nothing.
                if (f == SpField.NONE || now - z.spMs > PENDING_MS ||
                    (z.valid && z.spSent && z.reported(f) == z.sp)
                ) {
                    z.spPending = false
                }
            }
        }
    }

    fun pickMode(zone: Int, mode: Int, now: Long) {
        if (zone !in 0 until ZONES || !zones[zone].valid) return
        val z = zones[zone]
        z.modePending = true
        z.mode = mode
        z.modeMs = now
        z.spPending = false   // the new mode may use the other set point: drop an unsent one
        sendMode(zone, now)
    }

    fun pickModeAll(mode: Int, now: Long) {
        for (i in 0 until ZONES) pickMode(i, mode, now)
    }

    fun bump(zone: Int, delta: Int, now: Long) {
        if (zone !in 0 until ZONES || !zones[zone].valid) return
        val z = zones[zone]
        val cur = z.shownSetpoint ?: return
        z.sp = (cur + delta).coerceIn(SP_MIN_F, SP_MAX_F)
        z.spPending = true
        z.spSent = false
        z.spMs = now
    }

    /** Sends a settled set point and repeats unconfirmed changes. Call ~4x/s. */
    fun tick(now: Long) {
        for (i in 0 until ZONES) {
            val z = zones[i]
            if (z.modePending && now - z.modeMs <= PENDING_MS && now - z.modeSentMs >= RESEND_MS) {
                sendMode(i, now)
            }
            if (z.spPending && now - z.spMs <= PENDING_MS &&
                (if (z.spSent) now - z.spSentMs >= RESEND_MS else now - z.spMs >= DEBOUNCE_MS)
            ) {
                sendSp(i, now)
            }
        }
    }

    fun anyValid(): Boolean = zones.any { it.valid }

    fun allIn(mode: Int): Boolean = anyValid() && zones.all { !it.valid || it.shownMode == mode }

    private fun sendMode(zone: Int, now: Long) {
        val z = zones[zone]
        z.modeSentMs = now
        send(zone, FireflyDgn.OP_MODE, z.mode)
    }

    private fun sendSp(zone: Int, now: Long) {
        val z = zones[zone]
        val op = if (spField(z.shownMode) == SpField.COOL) FireflyDgn.OP_COOL_SP else FireflyDgn.OP_HEAT_SP
        z.spSent = true
        z.spSentMs = now
        send(zone, op, z.sp)
    }

    companion object {
        const val ZONES = 3
        const val SP_MIN_F = 45
        const val SP_MAX_F = 95
        const val DEBOUNCE_MS = 650L
        const val RESEND_MS = 5000L
        const val PENDING_MS = 25000L

        internal fun spField(mode: Int): SpField = when (mode) {
            FireflyDgn.MODE_COOL -> SpField.COOL
            FireflyDgn.MODE_HEAT, FireflyDgn.MODE_AQUA_HOT -> SpField.HEAT
            else -> SpField.NONE
        }
    }
}
