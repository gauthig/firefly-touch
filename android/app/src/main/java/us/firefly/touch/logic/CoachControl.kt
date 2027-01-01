package us.firefly.touch.logic

import us.firefly.touch.ble.LinkState
import us.firefly.touch.protocol.PhoneLink

/**
 * The coach model and every rule about what a tap sends, without Android: the
 * ViewModel owns one, feeds it status bytes and a clock, and draws what it reports.
 * Every method takes `now` (monotonic ms), so the tests drive it with a fake clock.
 *
 * [send] writes one command; false = not connected (nothing was queued).
 */
class CoachControl(demo: Boolean = false, private val send: (ByteArray) -> Boolean) {

    var store = CoachStore(demo)
        private set
    var climate = newClimate()
        private set

    private fun newClimate() = ClimateLogic { zone, op, arg -> send(PhoneLink.hvac(zone, op, arg)) }

    /** When this connection signed in; the first LINK report is due within 15 s. */
    private var signedInMs = -1L

    // ----------------------------------------------------------- session --

    fun signedIn(now: Long) {
        store.connected()
        signedInMs = now
        valveStamp.fill(-1)
    }

    /** The link dropped: readings go stale, and a ramp can no longer be stopped by us. */
    fun linkDown() {
        store.disconnected()
        ramp = null
        pending.clear()
    }

    fun status(raw: ByteArray, now: Long): Boolean {
        if (!store.apply(raw, now)) return false
        if (raw[0].toInt() == PhoneLink.MSG_DGN) feedClimate(now)
        noteValves()
        return true
    }

    /**
     * Back to nothing (switching between the demo and the real coach). A ramp still
     * running is stopped first, through the old link, so no light is left ramping.
     */
    fun reset(demo: Boolean) {
        stopRamp()
        store = CoachStore(demo)
        climate = newClimate()
        pending.clear()
        noAnswerUntil.clear()
        rampUpNext.clear()
        valveSeen = List(2) { ValveTap.Seen() }
        valveStamp.fill(-1)
        signedInMs = -1
    }

    fun tick(now: Long) {
        feedClimate(now)   // also notices a zone going quiet
        climate.tick(now)
        confirmTick(now)
        rampTick(now)
    }

    // ------------------------------------------------------------ lights --

    enum class Cmd { NONE, WAITING, NO_ANSWER }

    private class Pending(val def: LightDef, val wantOn: Boolean, val sentMs: Long, var retried: Boolean)

    private val pending = mutableMapOf<Int, Pending>()
    private val noAnswerUntil = mutableMapOf<Int, Long>()

    fun lightCmd(index: Int, now: Long): Cmd = when {
        pending.containsKey(index) -> Cmd.WAITING
        (noAnswerUntil[index] ?: 0L) > now -> Cmd.NO_ANSWER
        else -> Cmd.NONE
    }

    private fun onOff(def: LightDef, on: Boolean) =
        PhoneLink.dimmer(def.instances[0], if (on) PhoneLink.DimAction.ON else PhoneLink.DimAction.OFF)

    /**
     * Tap: an explicit ON or OFF (the hub drives every instance of the fixture). Like
     * ui_dimmer_button.c, no status within 800 ms sends it once more; none by 1.6 s shows
     * "No answer" for 3 s. The tile itself changes only when a status arrives.
     * False = the light's state is not known ("--"): nothing is sent.
     */
    fun tapLight(def: LightDef, now: Long): Boolean {
        val v = store.state.light(def, now) ?: return false
        if (ramp?.def?.index == def.index) stopRamp()
        val wantOn = !v.on
        noAnswerUntil.remove(def.index)
        pending[def.index] = Pending(def, wantOn, now, false)
        if (!send(onOff(def, wantOn))) noAnswer(def.index, now)
        return true
    }

    private fun noAnswer(index: Int, now: Long) {
        pending.remove(index)
        noAnswerUntil[index] = now + NO_ANSWER_SHOW_MS
    }

    /** The BLE write of [cmd] failed (the transport reports it after the fact). */
    fun commandFailed(cmd: ByteArray, now: Long) {
        val c = PhoneLink.decodeCommand(cmd) as? PhoneLink.Command.Dimmer ?: return
        if (c.action != PhoneLink.DimAction.ON && c.action != PhoneLink.DimAction.OFF) return
        pending.values.firstOrNull { c.instance in it.def.instances }?.let { noAnswer(it.def.index, now) }
    }

    private fun confirmTick(now: Long) {
        for (p in pending.values.toList()) {
            val v = store.state.light(p.def, now)
            when {
                v != null && v.on == p.wantOn -> pending.remove(p.def.index)
                now - p.sentMs > 2 * CONFIRM_MS -> noAnswer(p.def.index, now)
                now - p.sentMs > CONFIRM_MS && !p.retried -> {
                    p.retried = true
                    send(onOff(p.def, p.wantOn))
                }
            }
        }
    }

    /** ALL ON / ALL OFF: the hub runs the sweep, one load per 100 ms. */
    fun allLights(on: Boolean): Boolean = send(PhoneLink.sweep(on))

    // -------------------------------------------------------------- ramp --

    private class Ramp(val def: LightDef, val action: PhoneLink.DimAction, val startMs: Long, var lastMs: Long)

    private var ramp: Ramp? = null
    private val rampUpNext = mutableMapOf<Int, Boolean>()

    /** The light ramping now, if any. One at a time. */
    val rampingIndex: Int? get() = ramp?.def?.index

    /**
     * A hold that really lasted the long-press time: ramp, re-sent every 250 ms,
     * direction alternating per hold. A second hold stops the first. False = unknown.
     */
    fun holdStart(def: LightDef, now: Long): Boolean {
        val v = store.state.light(def, now) ?: return false
        stopRamp()
        var up = rampUpNext[def.index] ?: true
        if (!v.on) up = true else if (v.percent >= 100) up = false
        val action = if (up) PhoneLink.DimAction.UP else PhoneLink.DimAction.DOWN
        ramp = Ramp(def, action, now, now)
        send(PhoneLink.dimmer(def.instances[0], action))
        return true
    }

    fun holdEnd(def: LightDef) {
        if (ramp?.def?.index == def.index) stopRamp()
    }

    /** STOP the ramp if one is running. Always sends the STOP; safe to call twice. */
    fun stopRamp() {
        val r = ramp ?: return
        ramp = null
        rampUpNext[r.def.index] = r.action == PhoneLink.DimAction.DOWN
        send(PhoneLink.dimmer(r.def.instances[0], PhoneLink.DimAction.STOP))
    }

    private fun rampTick(now: Long) {
        val r = ramp ?: return
        if (now - r.startMs >= RAMP_CAP_MS) return stopRamp()
        if (now - r.lastMs >= RAMP_REPEAT_MS) {
            r.lastMs = now
            send(PhoneLink.dimmer(r.def.instances[0], r.action))
        }
    }

    // ----------------------------------------------------------- climate --

    private fun feedClimate(now: Long) {
        val s = store.state
        climate.status(
            (0 until ClimateLogic.ZONES).map { z ->
                s.hvacZone(z, now)?.let { ClimateLogic.Reading(it.mode, it.coolSpF, it.heatSpF, it.insideF, it.currentMode) }
            },
            now,
        )
    }

    // ------------------------------------------------------------ valves --

    /**
     * What one valve shows. [notClosed] is the alarm: set by anything but a closed
     * reading and cleared only by one, through silence and reconnects. [stale] = the
     * gateway or the node is not being heard, so [position] cannot be believed.
     */
    data class Valve(val valve: Int, val position: Int, val notClosed: Boolean, val stale: Boolean)

    private var valveSeen = List(2) { ValveTap.Seen() }
    private val valveStamp = LongArray(2) { -1 }

    private fun noteValves() {
        for (i in 0..1) {
            val st = store.state.valves[i] ?: continue
            if (st.ms == valveStamp[i]) continue
            valveStamp[i] = st.ms
            if (st.value.nodeFresh) valveSeen[i].note(st.value.position, st.ms) else valveSeen[i].lost = true
        }
    }

    fun valves(now: Long): List<Valve> {
        val gw = store.state.gatewayOk(now)
        return (0..1).map { i ->
            val pos = if (gw) valveSeen[i].position(now) else ValveTap.POS_UNKNOWN
            Valve(i, pos, valveSeen[i].notClosed, !gw || pos == ValveTap.POS_OFFLINE)
        }
    }

    // -------------------------------------------------------------- link --

    enum class Phase { CONNECTING, LOST, READY }

    fun phase(link: LinkState, now: Long): Phase {
        val s = store.state
        return when (link) {
            LinkState.Ready -> when {
                s.link == null -> if (signedInMs >= 0 && now - signedInMs < CoachState.LINK_STALE_MS) Phase.CONNECTING else Phase.LOST
                !s.g6Ok(now) -> Phase.LOST
                else -> Phase.READY
            }
            is LinkState.Connecting -> if (link.afterLoss) Phase.LOST else Phase.CONNECTING
            is LinkState.SigningIn -> if (link.afterLoss) Phase.LOST else Phase.CONNECTING
            is LinkState.Waiting, is LinkState.Failed, is LinkState.PairAgain -> Phase.LOST
            else -> Phase.CONNECTING
        }
    }

    /** One line under the header saying why there is no connection, or null. */
    fun reason(link: LinkState, now: Long): String? {
        val s = store.state
        return when (link) {
            is LinkState.Waiting -> "Phone can't reach the coach (Bluetooth), trying again in ${link.seconds} s"
            is LinkState.Connecting -> if (link.afterLoss) "Phone can't reach the coach (Bluetooth), trying again now" else null
            is LinkState.SigningIn -> if (link.afterLoss) "Phone can't reach the coach (Bluetooth), trying again now" else null
            LinkState.Ready -> {
                val l = s.link
                when {
                    l == null -> if (signedInMs >= 0 && now - signedInMs >= CoachState.LINK_STALE_MS)
                        "Connected, but no news from the coach for ${(now - signedInMs) / 1000} s" else null
                    now - l.ms >= CoachState.LINK_STALE_MS -> "Connected, but no news from the coach for ${(now - l.ms) / 1000} s"
                    !l.value.g6 -> "Connected, but the coach system isn't answering"
                    else -> null
                }
            }
            else -> null
        }
    }

    /** The light list has not come after 10 s of being signed in. */
    fun catalogStalled(link: LinkState, now: Long): Boolean =
        link == LinkState.Ready && store.state.catalog.isEmpty() && signedInMs >= 0 && now - signedInMs > CATALOG_WAIT_MS

    // ------------------------------------------------------------ header --

    enum class Level { ERR, WARN, NORMAL, DIM }

    data class Alert(val text: String, val level: Level, val blink: Boolean)

    /**
     * Header, top right, in the panels' order (#133): valve not closed, then the
     * connection, then a tank at 89 % or more, VALVE CTRL OFFLINE, then the fuller
     * of grey and black.
     */
    fun alert(link: LinkState, now: Long): Alert {
        val v = valves(now)
        val open = v.filter { it.notClosed }
        if (open.isNotEmpty()) {
            val name = if (open.size == 2) "BOTH VALVES" else "${valveName(open[0].valve)} VALVE"
            return Alert("$name OPEN", Level.ERR, true)
        }
        when (phase(link, now)) {
            Phase.CONNECTING -> return Alert("CONNECTING…", Level.DIM, false)
            Phase.LOST -> return Alert("NO CONNECTION", Level.WARN, false)
            Phase.READY -> Unit
        }
        val f = TankWarn.fuller(store.state, now)
        if (f != null && f.level == TankWarn.Level.FULL) return Alert("${f.name} ${f.pct}%", Level.ERR, true)
        if (v.any { it.position == ValveTap.POS_OFFLINE }) return Alert("VALVE CTRL OFFLINE", Level.WARN, false)
        if (f == null) return Alert("Tanks --", Level.DIM, false)
        return Alert("${f.name} ${f.pct}%", if (f.level == TankWarn.Level.WARN) Level.WARN else Level.NORMAL, false)
    }

    companion object {
        const val CONFIRM_MS = 800L
        const val NO_ANSWER_SHOW_MS = 3000L
        const val RAMP_REPEAT_MS = 250L
        const val RAMP_CAP_MS = 10_000L
        const val CATALOG_WAIT_MS = 10_000L

        fun valveName(v: Int) = if (v == 0) "GREY" else "BLACK"
    }
}
