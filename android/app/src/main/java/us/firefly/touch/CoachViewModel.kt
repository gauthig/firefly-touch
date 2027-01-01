package us.firefly.touch

import android.app.Application
import android.content.Context
import android.os.SystemClock
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import us.firefly.touch.ble.BleHub
import us.firefly.touch.ble.DemoHub
import us.firefly.touch.ble.HubListener
import us.firefly.touch.ble.HubTransport
import us.firefly.touch.ble.LinkState
import us.firefly.touch.ble.SecretStore
import us.firefly.touch.logic.ClimateLogic
import us.firefly.touch.logic.CoachState
import us.firefly.touch.logic.CoachStore
import us.firefly.touch.logic.LightDef
import us.firefly.touch.logic.ValveTap
import us.firefly.touch.protocol.FireflyDgn
import us.firefly.touch.protocol.PhoneLink

enum class Section(val title: String) { HOME("HOME"), LIGHTS("LIGHTS"), TANKS("TANKS"), CLIMATE("CLIMATE"), POWER("POWER"), SETTINGS("SETTINGS") }

/** One climate zone as drawn. setpoint null = the mode has none (fan, off, auto). */
data class ZoneView(
    val zone: Int, val valid: Boolean, val mode: Int, val setpoint: Int?, val pending: Boolean,
    val insideF: Int?, val running: Int, val modePending: Boolean = false,
)

data class ValveView(val valve: Int, val view: ValveTap.View, val offersOpen: Boolean, val notClosed: Boolean)

/** Everything a screen needs, rebuilt on every status and every 250 ms tick. */
data class UiModel(
    val coach: CoachState = CoachState(),
    val now: Long = 0,
    val link: LinkState = LinkState.Idle,
    val hubInfo: String? = null,
    val zones: List<ZoneView> = emptyList(),
    val valves: List<ValveView> = emptyList(),
    val section: Section = Section.LIGHTS,
    val demo: Boolean = false,
    val askBiometric: Boolean = false,
    val notice: String? = null,
)

/**
 * The coach model and the one connection. Lives across folding and unfolding (a
 * configuration change), so the screen and the Bluetooth link survive it.
 */
class CoachViewModel(app: Application) : AndroidViewModel(app), HubListener {
    private val prefs = app.getSharedPreferences("settings", Context.MODE_PRIVATE)
    private var store = CoachStore()
    private var hub: HubTransport? = null

    private val _ui = MutableStateFlow(UiModel(askBiometric = prefs.getBoolean(K_BIOMETRIC, false)))
    val ui: StateFlow<UiModel> = _ui

    private val climate = ClimateLogic { zone, op, arg -> hub?.send(PhoneLink.hvac(zone, op, arg)) }
    private val valveSeen = List(2) { ValveTap.Seen() }
    private val valveBtn = List(2) { ValveTap.Button() }
    private val valveStamp = LongArray(2) { -1 }

    private var stateJob: Job? = null

    /** The first start of this ViewModel; later calls (fold, rotation) change nothing. */
    fun ensureStarted(demo: Boolean) {
        if (hub == null) begin(demo)
    }

    /** Switch between the real coach and the demo. */
    fun begin(demo: Boolean) {
        if (hub != null && _ui.value.demo == demo) return
        hub?.stop()
        store = CoachStore(demo)
        val t: HubTransport = if (demo) DemoHub(viewModelScope, this)
        else BleHub(getApplication(), viewModelScope, SecretStore(getApplication()), this)
        hub = t
        _ui.value = _ui.value.copy(demo = demo)
        stateJob?.cancel()
        stateJob = viewModelScope.launch { t.state.collect { rebuild() } }
        t.start()
    }

    fun retry() = hub?.start()
    fun pair() = hub?.pair()

    fun forget() {
        hub?.forget()
        store.disconnected()
        rebuild()
    }

    fun select(s: Section) {
        _ui.value = _ui.value.copy(section = s)
    }

    fun setBiometric(on: Boolean) {
        prefs.edit().putBoolean(K_BIOMETRIC, on).apply()
        _ui.value = _ui.value.copy(askBiometric = on)
    }

    /** Fingerprint on opening (spec §5.1 layer 4): phone-only, the hub is not involved. */
    private val _locked = MutableStateFlow(prefs.getBoolean(K_BIOMETRIC, false))
    val locked: StateFlow<Boolean> = _locked

    fun lock() {
        if (_ui.value.askBiometric) _locked.value = true
    }

    fun unlock() {
        _locked.value = false
    }

    fun notice(text: String) {
        _ui.value = _ui.value.copy(notice = text)
    }

    fun dismissNotice() {
        _ui.value = _ui.value.copy(notice = null)
    }

    // ------------------------------------------------------- HubListener --

    override fun onSignedIn() {
        store.connected()
        valveStamp.fill(-1)
        rebuild()
    }

    override fun onStatus(message: ByteArray) {
        val now = SystemClock.elapsedRealtime()
        if (store.apply(message, now)) {
            if (message[0].toInt() == PhoneLink.MSG_DGN) feedClimate(now)
            rebuild()
        }
    }

    override fun onLinkDown() {
        store.disconnected()
        rebuild()
    }

    // ------------------------------------------------------------ lights --

    private data class Pending(val def: LightDef, val wantOn: Boolean, val sentMs: Long, var retried: Boolean)

    private val pending = mutableMapOf<Int, Pending>()
    private val rampUpNext = mutableMapOf<Int, Boolean>()
    private var rampJob: Job? = null

    /**
     * Tap: an explicit ON or OFF (the hub drives every instance of the fixture). Like
     * ui_dimmer_button.c: if no status confirms it within 800 ms, send it once more.
     * The button itself changes only when the status arrives.
     */
    fun tapLight(def: LightDef) {
        val now = SystemClock.elapsedRealtime()
        val v = store.state.light(def, now) ?: return
        val wantOn = !v.on
        send(PhoneLink.dimmer(def.instances[0], if (wantOn) PhoneLink.DimAction.ON else PhoneLink.DimAction.OFF))
        pending[def.index] = Pending(def, wantOn, now, false)
    }

    private fun confirmTick(now: Long) {
        val it = pending.values.iterator()
        while (it.hasNext()) {
            val p = it.next()
            val v = store.state.light(p.def, now)
            when {
                v != null && v.on == p.wantOn -> it.remove()
                now - p.sentMs > CONFIRM_MS && !p.retried -> {
                    p.retried = true
                    send(PhoneLink.dimmer(p.def.instances[0], if (p.wantOn) PhoneLink.DimAction.ON else PhoneLink.DimAction.OFF))
                }
                now - p.sentMs > 2 * CONFIRM_MS -> it.remove()
            }
        }
    }

    /** Hold: ramp while held, re-sent every 250 ms; directions alternate per hold. */
    fun holdStart(def: LightDef) {
        val now = SystemClock.elapsedRealtime()
        val v = store.state.light(def, now) ?: return
        var up = rampUpNext[def.index] ?: true
        if (!v.on) up = true else if (v.percent >= 100) up = false
        rampUpNext[def.index] = up
        val action = if (up) PhoneLink.DimAction.UP else PhoneLink.DimAction.DOWN
        rampJob?.cancel()
        rampJob = viewModelScope.launch {
            while (isActive) {
                send(PhoneLink.dimmer(def.instances[0], action))
                delay(RAMP_REPEAT_MS)
            }
        }
    }

    fun holdEnd(def: LightDef) {
        if (rampJob == null) return
        rampJob?.cancel()
        rampJob = null
        rampUpNext[def.index] = !(rampUpNext[def.index] ?: true)
        send(PhoneLink.dimmer(def.instances[0], PhoneLink.DimAction.STOP))
    }

    /** ALL LIGHTS: the hub runs the sweep, one load per 100 ms. */
    fun allLights(on: Boolean) = send(PhoneLink.sweep(on))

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

    fun pickMode(zone: Int, mode: Int) = climate.pickMode(zone, mode, SystemClock.elapsedRealtime()).also { rebuild() }
    fun pickModeAll(mode: Int) = climate.pickModeAll(mode, SystemClock.elapsedRealtime()).also { rebuild() }
    fun bump(zone: Int, delta: Int) = climate.bump(zone, delta, SystemClock.elapsedRealtime()).also { rebuild() }

    // ------------------------------------------------------------ valves --

    /**
     * The valve button runs the panels' rules for what it shows. Sending is not
     * possible yet: the hub does not accept a valve command from the phone.
     * TODO(#142 spec §5.4): VALVE_OPEN_ARM / VALVE_OPEN_CONFIRM / VALVE_CLOSE with the
     * hub's one-time token, once phone_link defines the frames. Do not invent them here.
     */
    fun pressValve(valve: Int) {
        val now = SystemClock.elapsedRealtime()
        val b = valveBtn[valve]
        val what = b.press(now)
        if (what != ValveTap.Send.NONE) {
            b.sent(what, queued = false, now = now)
            _ui.value = _ui.value.copy(notice = "Dump valves can't be worked from the phone yet: the hub needs an update (spec §5.4). Use a wall panel.")
        }
        rebuild()
    }

    // ---------------------------------------------------------- settings --

    fun setPower(dbm: Int) = send(PhoneLink.power(dbm))

    private fun send(cmd: ByteArray) {
        if (hub?.send(cmd) != true) {
            _ui.value = _ui.value.copy(notice = "Not connected to the coach")
        }
    }

    // -------------------------------------------------------------- view --

    private fun rebuild() {
        val now = SystemClock.elapsedRealtime()
        val s = store.state
        val gw = s.gatewayOk(now)
        for (i in 0..1) {
            val st = s.valves[i]
            if (st != null && st.ms != valveStamp[i]) {
                valveStamp[i] = st.ms
                if (st.value.nodeFresh) valveSeen[i].note(st.value.position, st.ms) else valveSeen[i].lost = true
            }
            valveBtn[i].update(if (gw) valveSeen[i].position(now) else ValveTap.POS_UNKNOWN, now)
        }
        val h = hub
        _ui.value = _ui.value.copy(
            coach = s,
            now = now,
            link = h?.state?.value ?: LinkState.Idle,
            hubInfo = h?.hubInfo?.value,
            zones = climate.zones.mapIndexed { i, z ->
                ZoneView(i, z.valid, z.shownMode, z.shownSetpoint, z.pending, if (z.valid) z.last.insideF else null, z.last.currentMode, z.modePending)
            },
            valves = (0..1).map { i ->
                ValveView(i, valveBtn[i].view, valveBtn[i].offersOpen, gw && valveSeen[i].notClosed)
            },
        )
    }

    // Last in the class: the ticker runs at once (Main.immediate), so every field
    // above must already be initialised.
    init {
        viewModelScope.launch {
            while (isActive) {
                val now = SystemClock.elapsedRealtime()
                feedClimate(now)   // also notices a zone going quiet
                climate.tick(now)
                confirmTick(now)
                rebuild()
                delay(250)
            }
        }
    }

    override fun onCleared() {
        hub?.stop()
    }

    companion object {
        private const val K_BIOMETRIC = "ask_biometric"
        private const val CONFIRM_MS = 800L
        private const val RAMP_REPEAT_MS = 250L

        val MODES = listOf(
            FireflyDgn.MODE_COOL to "COOL", FireflyDgn.MODE_HEAT to "HEAT", FireflyDgn.MODE_AQUA_HOT to "AQUA",
            FireflyDgn.MODE_FAN to "FAN", FireflyDgn.MODE_OFF to "OFF",
        )

        fun modeName(mode: Int): String = when (mode) {
            FireflyDgn.MODE_OFF -> "OFF"
            FireflyDgn.MODE_FAN -> "FAN"
            FireflyDgn.MODE_COOL -> "COOL"
            FireflyDgn.MODE_AQUA_HOT -> "AQUA"
            FireflyDgn.MODE_HEAT -> "HEAT"
            FireflyDgn.MODE_AUTO -> "AUTO"
            else -> "MODE $mode"
        }
    }
}
