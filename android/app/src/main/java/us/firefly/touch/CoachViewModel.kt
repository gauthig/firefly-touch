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
import us.firefly.touch.logic.CoachControl
import us.firefly.touch.logic.CoachState
import us.firefly.touch.logic.LightDef
import us.firefly.touch.protocol.FireflyDgn
import us.firefly.touch.protocol.PhoneLink

enum class Section(val title: String) {
    HOME("HOME"), LIGHTS("LIGHTS"), TANKS("TANKS"), CLIMATE("CLIMATE"), POWER("POWER"), SETTINGS("SETUP"),
}

/** One climate zone as drawn. setpoint null = the mode has none (fan, off, auto). */
data class ZoneView(
    val zone: Int, val valid: Boolean, val mode: Int, val setpoint: Int?, val pending: Boolean,
    val insideF: Int?, val running: Int, val modePending: Boolean = false,
)

/** Everything a screen needs, rebuilt on every status and every 250 ms tick. */
data class UiModel(
    val coach: CoachState = CoachState(),
    val now: Long = 0,
    val link: LinkState = LinkState.Idle,
    val phase: CoachControl.Phase = CoachControl.Phase.CONNECTING,
    val reason: String? = null,
    val alert: CoachControl.Alert = CoachControl.Alert("", CoachControl.Level.DIM, false),
    val hubInfo: String? = null,
    val zones: List<ZoneView> = emptyList(),
    val valves: List<CoachControl.Valve> = emptyList(),
    val lightCmd: Map<Int, CoachControl.Cmd> = emptyMap(),
    val rampingIndex: Int? = null,
    val catalogStalled: Boolean = false,
    val section: Section = Section.LIGHTS,
    val demo: Boolean = false,
    val askBiometric: Boolean = false,
    val notice: String? = null,
)

/**
 * The one connection and the screen state. Lives across folding and unfolding (a
 * configuration change), so the screen and the Bluetooth link survive it. The rules
 * live in [CoachControl], which has no Android in it and is unit-tested.
 */
class CoachViewModel(app: Application) : AndroidViewModel(app), HubListener {
    private val prefs = app.getSharedPreferences("settings", Context.MODE_PRIVATE)
    private var hub: HubTransport? = null
    private val control = CoachControl(false) { hub?.send(it) == true }

    private val _ui = MutableStateFlow(UiModel(askBiometric = prefs.getBoolean(K_BIOMETRIC, false)))
    val ui: StateFlow<UiModel> = _ui

    private var stateJob: Job? = null
    private var graceJob: Job? = null

    private fun now() = SystemClock.elapsedRealtime()

    /** The first start of this ViewModel; later calls (fold, rotation) change nothing. */
    fun ensureStarted(demo: Boolean, scenario: String? = null) {
        if (hub == null) begin(demo, scenario)
    }

    /**
     * Switch between the real coach and the demo. Everything the old coach left behind
     * goes: a ramp is stopped through the old link first, then climate, pending taps
     * and the valve latch are rebuilt from nothing.
     */
    fun begin(demo: Boolean, scenario: String? = null) {
        if (hub != null && _ui.value.demo == demo) return
        control.reset(demo)
        hub?.stop()
        val t: HubTransport = if (demo) DemoHub(viewModelScope, this, scenario)
        else BleHub(getApplication(), viewModelScope, SecretStore(getApplication()), this)
        hub = t
        _ui.value = _ui.value.copy(demo = demo, notice = null)
        stateJob?.cancel()
        stateJob = viewModelScope.launch { t.state.collect { rebuild() } }
        t.start()
    }

    fun retry() = hub?.start()
    fun pair() = hub?.pair()
    fun cancelPairing() = hub?.cancelPairing()
    fun resync() = hub?.resync()

    /** PAIR AGAIN: forget the old bond and secret, then pair. */
    fun pairAgain() = hub?.forget(thenPair = true)

    fun forget() {
        control.stopRamp()
        hub?.forget()
        rebuild()
    }

    /** The app went to the background: stop any ramp, and drop the link after 60 s. */
    fun background() {
        control.stopRamp()
        lock()
        if (_ui.value.demo) return
        graceJob?.cancel()
        graceJob = viewModelScope.launch {
            delay(GRACE_MS)
            hub?.stop()
        }
    }

    /** Back in front: keep the link if it is still up, else connect again. */
    fun foreground() {
        graceJob?.cancel()
        graceJob = null
        hub?.start()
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
        control.signedIn(now())
        rebuild()
    }

    override fun onStatus(message: ByteArray) {
        if (control.status(message, now())) rebuild()
    }

    override fun onLinkDown() {
        control.linkDown()
        rebuild()
    }

    override fun onCommandFailed(command: ByteArray) {
        viewModelScope.launch {
            control.commandFailed(command, now())
            rebuild()
        }
    }

    // ------------------------------------------------------------ lights --

    fun tapLight(def: LightDef) {
        if (!control.tapLight(def, now())) notice(NOT_CONNECTED)
        rebuild()
    }

    fun holdStart(def: LightDef): Boolean = control.holdStart(def, now()).also { rebuild() }

    fun holdEnd(def: LightDef) {
        control.holdEnd(def)
        rebuild()
    }

    /** TalkBack's long-press: start a ramp, or stop the one running on this light. */
    fun holdToggle(def: LightDef) {
        if (control.rampingIndex == def.index) holdEnd(def) else if (!holdStart(def)) notice(NOT_CONNECTED)
    }

    fun allLights(on: Boolean) {
        if (!control.allLights(on)) notice(NOT_CONNECTED)
    }

    // ----------------------------------------------------------- climate --

    fun pickMode(zone: Int, mode: Int) = control.climate.pickMode(zone, mode, now()).also { rebuild() }
    fun pickModeAll(mode: Int) = control.climate.pickModeAll(mode, now()).also { rebuild() }
    fun bump(zone: Int, delta: Int) = control.climate.bump(zone, delta, now()).also { rebuild() }

    // ---------------------------------------------------------- settings --

    fun setPower(dbm: Int) {
        if (hub?.send(PhoneLink.power(dbm)) != true) notice(NOT_CONNECTED)
    }

    // -------------------------------------------------------------- view --

    private fun rebuild() {
        val now = now()
        val s = control.store.state
        val link = hub?.state?.value ?: LinkState.Idle
        _ui.value = _ui.value.copy(
            coach = s,
            now = now,
            link = link,
            phase = control.phase(link, now),
            reason = control.reason(link, now),
            alert = control.alert(link, now),
            hubInfo = hub?.hubInfo?.value,
            zones = control.climate.zones.mapIndexed { i, z ->
                ZoneView(i, z.valid, z.shownMode, z.shownSetpoint, z.pending, if (z.valid) z.last.insideF else null, z.last.currentMode, z.modePending)
            },
            valves = control.valves(now),
            lightCmd = s.catalog.associate { it.index to control.lightCmd(it.index, now) }.filterValues { it != CoachControl.Cmd.NONE },
            rampingIndex = control.rampingIndex,
            catalogStalled = control.catalogStalled(link, now),
        )
    }

    // Last in the class: the ticker runs at once (Main.immediate), so every field
    // above must already be initialised.
    init {
        viewModelScope.launch {
            while (isActive) {
                control.tick(now())
                rebuild()
                delay(250)
            }
        }
    }

    override fun onCleared() {
        control.stopRamp()
        hub?.stop()
    }

    companion object {
        private const val K_BIOMETRIC = "ask_biometric"
        private const val GRACE_MS = 60_000L
        const val NOT_CONNECTED = "Not connected to the coach"

        /** Two rows on the screen: COOL HEAT AQUA / FAN OFF. */
        val MODE_ROWS = listOf(
            listOf(FireflyDgn.MODE_COOL to "COOL", FireflyDgn.MODE_HEAT to "HEAT", FireflyDgn.MODE_AQUA_HOT to "AQUA"),
            listOf(FireflyDgn.MODE_FAN to "FAN", FireflyDgn.MODE_OFF to "OFF"),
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
