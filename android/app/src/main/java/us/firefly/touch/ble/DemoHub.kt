package us.firefly.touch.ble

import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import us.firefly.touch.protocol.FireflyDgn
import us.firefly.touch.protocol.PhoneLink

/**
 * A pretend coach for seeing the app without a hub (the DEMO button, or
 * `adb shell am start -n us.firefly.touch/.MainActivity --ez demo true`).
 *
 * It speaks the same bytes as the hub: it encodes status messages and the app decodes
 * them through the normal path, and it acts on the app's command bytes the way the
 * coach would (a light changes only when the "bus" reports it, the thermostat confirms
 * a change two seconds later). The light list here is sample data for the demo only;
 * a real connection takes its list from the hub's catalog.
 */
class DemoHub(
    private val scope: CoroutineScope,
    private val listener: HubListener,
    /** For screenshots: "valve" (grey valve open), "full" (black 92 %), "lost", "connecting". */
    private val scenario: String? = null,
) : HubTransport {
    private val _state = MutableStateFlow<LinkState>(LinkState.Idle)
    override val state: StateFlow<LinkState> = _state
    override val hubInfo: StateFlow<String?> = MutableStateFlow("DEMO coach (no hub)")

    private var job: Job? = null
    private var ramp: Job? = null
    private var dbm = PhoneLink.POWER_NORMAL

    private data class L(val i0: Int, val i1: Int, val inside: Boolean, val name: String)

    private val catalog = listOf(
        L(24, 0, true, "Entry"), L(25, 0, true, "Center spots"), L(26, 27, true, "Ceiling diamonds"),
        L(30, 0, true, "Side ceiling, seats"), L(31, 0, true, "Side ceiling, sofa"), L(32, 0, true, "Theater seating"),
        L(33, 0, true, "Dinette"), L(34, 0, true, "Sink / counter"), L(35, 0, true, "Midship"),
        L(22, 0, true, "Stool room"), L(17, 0, true, "Bedroom ceiling"), L(18, 0, true, "Bed reading"),
        L(19, 0, true, "Bedroom accent"), L(20, 0, true, "Vanity"), L(21, 0, true, "Step"),
        L(13, 14, true, "Rear bath ceiling"), L(16, 0, true, "Bath accent"),
        L(38, 0, false, "Awning, driver"), L(39, 0, false, "Awning, passenger"), L(42, 0, false, "Porch"),
        L(37, 0, false, "Under slide"), L(43, 0, false, "Cargo bays"), L(44, 45, false, "Hitch / patio"),
        L(46, 0, false, "Motion"),
    )

    private val levels = mutableMapOf(25 to 150, 32 to 120, 31 to 120, 33 to 200, 38 to 200)

    private data class Zone(var mode: Int, var cur: Int, var inside: Int, var cool: Int, var heat: Int)

    private val zones = listOf(
        Zone(FireflyDgn.MODE_COOL, 2, 65, 74, 68),
        Zone(FireflyDgn.MODE_HEAT, 4, 70, 76, 70),
        Zone(FireflyDgn.MODE_AQUA_HOT, 0, 75, 76, 66),
    )

    override fun start() {
        if (job != null) return
        if (scenario == "connecting") {
            _state.value = LinkState.Connecting(1)
            job = scope.launch { }
            return
        }
        _state.value = LinkState.Ready
        listener.onSignedIn()
        if (scenario == "lost") {
            job = scope.launch {
                catalog.forEachIndexed { i, l -> emit(PhoneLink.encodeCatalog(i, catalog.size, l.i0, l.i1, l.inside, l.name)) }
                emit(PhoneLink.encodeLink(PhoneLink.LINK_G6 or PhoneLink.LINK_GATEWAY, 2, 17, dbm))
                readings()
                delay(1000)
                listener.onLinkDown()
                while (isActive) {
                    for (s in 5 downTo 1) {
                        _state.value = LinkState.Waiting(s)
                        delay(1000)
                    }
                }
            }
            return
        }
        job = scope.launch {
            catalog.forEachIndexed { i, l ->
                emit(PhoneLink.encodeCatalog(i, catalog.size, l.i0, l.i1, l.inside, l.name))
            }
            catalog.forEach { l -> for (inst in listOf(l.i0, l.i1).filter { it != 0 }) light(inst) }
            while (isActive) {
                emit(PhoneLink.encodeLink(PhoneLink.LINK_G6 or PhoneLink.LINK_GATEWAY, 2, 17, dbm))
                readings()
                delay(2000)
            }
        }
    }

    override fun stop() {
        job?.cancel()
        job = null
        _state.value = LinkState.Idle
    }

    override fun pair() = start()

    override fun cancelPairing() = Unit

    override fun resync() = Unit

    override fun forget(thenPair: Boolean) = stop()

    override fun send(command: ByteArray): Boolean {
        val c = PhoneLink.decodeCommand(command) ?: return false
        scope.launch { act(c) }
        return true
    }

    private fun emit(m: ByteArray) = listener.onStatus(m)

    private fun light(inst: Int) {
        val lv = levels[inst] ?: 0
        emit(PhoneLink.encodeLight(inst, lv, lv > 0))
    }

    private fun members(inst: Int): List<Int> =
        catalog.firstOrNull { it.i0 == inst || it.i1 == inst }?.let { listOf(it.i0, it.i1).filter { i -> i != 0 } } ?: listOf(inst)

    private suspend fun act(c: PhoneLink.Command) {
        when (c) {
            is PhoneLink.Command.Dimmer -> {
                delay(150)   // the bus round trip
                val m = members(c.instance)
                when (c.action) {
                    PhoneLink.DimAction.ON -> m.forEach { levels[it] = 200; light(it) }
                    PhoneLink.DimAction.OFF -> m.forEach { levels[it] = 0; light(it) }
                    PhoneLink.DimAction.SET -> m.forEach { levels[it] = c.level; light(it) }
                    PhoneLink.DimAction.UP, PhoneLink.DimAction.DOWN -> if (ramp?.isActive != true) {
                        val step = if (c.action == PhoneLink.DimAction.UP) 10 else -10
                        ramp = scope.launch {
                            while (isActive) {
                                m.forEach { levels[it] = ((levels[it] ?: 0) + step).coerceIn(0, 200); light(it) }
                                delay(200)
                            }
                        }
                    }
                    PhoneLink.DimAction.STOP -> ramp?.cancel()
                }
            }
            is PhoneLink.Command.Sweep -> catalog.filter { it.inside }.forEach { l ->
                listOf(l.i0, l.i1).filter { it != 0 }.forEach { levels[it] = if (c.on) 200 else 0; light(it) }
                delay(100)
            }
            is PhoneLink.Command.Hvac -> {
                delay(2000)   // the thermostat's poll-and-release
                zones.getOrNull(c.zone)?.let { z ->
                    when (c.op) {
                        FireflyDgn.OP_MODE -> z.mode = c.arg
                        FireflyDgn.OP_COOL_SP -> z.cool = c.arg
                        FireflyDgn.OP_HEAT_SP -> z.heat = c.arg
                    }
                }
                readings()
            }
            is PhoneLink.Command.Power -> dbm = c.dbm
            is PhoneLink.Command.Time, PhoneLink.Command.Sync -> Unit
        }
    }

    private fun dgn(dgn: Int, vararg b: Int) = emit(PhoneLink.encodeDgn(dgn, ByteArray(8) { b[it].toByte() }))

    private fun readings() {
        // Tanks: instance, relative level, resolution (SeeLevel segments).
        emit(PhoneLink.encodeTank(byteArrayOf(0, 25, 32, -1, -1, -1, -1, -1)))
        emit(PhoneLink.encodeTank(byteArrayOf(1, if (scenario == "full") 26 else 11, 28, -1, -1, -1, -1, -1)))
        emit(PhoneLink.encodeTank(byteArrayOf(2, 11, 28, -1, -1, -1, -1, -1)))
        zones.forEachIndexed { i, z ->
            dgn(FireflyDgn.HVAC_STATUS, i, 3, z.mode, z.cur, 0x80, z.inside, z.cool, z.heat)
        }
        // Packs: 13.28 V, +2.3 A each, 38 %.
        for (p in 1..3) dgn(FireflyDgn.BATT_PACK1 + p - 1, p, 3, 38, 0x30, 0x05, 0x17, 0x00, 0xFF)
        for (p in 1..3) dgn(FireflyDgn.PACK_DETAIL, p, 0x70, 0x04, 0xB8, 0x0B, 0x82, 0x86, 0xFF)
        dgn(FireflyDgn.BANK_A, 1, 0x33, 38, 0x30, 0x05, 0x45, 0x00, 0xFF)   // 13.28 V, +6.9 A
        dgn(FireflyDgn.BANK_B, 1, 0x5C, 0x00, 0xFF, 0xFF, 0x82, 0x86, 1)   // +92 W, charging
        dgn(FireflyDgn.SHORE_PEDESTAL, 0, 2, 0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF)
        dgn(FireflyDgn.SHORE_LINE, 0, 0xA6, 0x04, 0x40, 0x01, 0x8A, 0x09, 0xC8)   // 119.0 V 32.0 A 2442 W 60 Hz
        dgn(FireflyDgn.SHORE_LINE, 1, 0xAA, 0x04, 0x2C, 0x01, 0x3C, 0x09, 0xC8)   // 119.4 V 30.0 A
        dgn(FireflyDgn.SOLAR_A, 1, 1, 2, 92, 0x30, 0x05, 0xE5, 0x1F)
        dgn(FireflyDgn.SOLAR_B, 1, 0x6E, 0x00, 0x5A, 0x00, 0x8A, 0x75, 0xFF)   // 1.10 A 90 W
        dgn(FireflyDgn.VALVE_STATUS, 0, if (scenario == "valve") FireflyDgn.VALVE_OPEN else FireflyDgn.VALVE_CLOSED, 3, 1, 0xFF, 0xFF, 0xFF, 0xFF)
        dgn(FireflyDgn.VALVE_STATUS, 1, FireflyDgn.VALVE_CLOSED, 3, 1, 0xFF, 0xFF, 0xFF, 0xFF)
        dgn(FireflyDgn.GW_HEARTBEAT, 1, 2, 12, 0xDC, 0x05, 0x7F, 0, 0xFF)
    }
}
