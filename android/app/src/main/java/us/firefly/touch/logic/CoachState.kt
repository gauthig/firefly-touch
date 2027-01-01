package us.firefly.touch.logic

import us.firefly.touch.protocol.FireflyDgn
import us.firefly.touch.protocol.PhoneLink

/** A reading and when it arrived (monotonic ms). */
data class Stamped<T>(val value: T, val ms: Long)

data class LightDef(val index: Int, val instances: List<Int>, val inside: Boolean, val name: String)

data class LightLevel(val level: Int, val on: Boolean)

/** What a light button shows. null level = "--". */
data class LightView(val on: Boolean, val percent: Int)

/**
 * Everything the hub has told this connection, as one immutable value. The UI shows
 * only this: a control's state comes from status reports, never from what was sent.
 * Missing or stale data reads as null ("--" on screen), never as a remembered value.
 */
data class CoachState(
    val connected: Boolean = false,
    val demo: Boolean = false,
    val link: Stamped<PhoneLink.Status.Link>? = null,
    val catalog: List<LightDef> = emptyList(),
    val lights: Map<Int, LightLevel> = emptyMap(),
    val tanks: Map<Int, Int?> = emptyMap(),
    val hvac: Map<Int, Stamped<FireflyDgn.HvacStatus>> = emptyMap(),
    val packs: Map<Int, Stamped<FireflyDgn.BattPack>> = emptyMap(),
    val packDetail: Map<Int, Stamped<FireflyDgn.PackDetail>> = emptyMap(),
    val bankA: Stamped<FireflyDgn.BankA>? = null,
    val bankB: Stamped<FireflyDgn.BankB>? = null,
    val shore: Map<Int, Stamped<FireflyDgn.ShoreLine>> = emptyMap(),
    val pedestal: Stamped<FireflyDgn.ShorePedestal>? = null,
    val solarA: Stamped<FireflyDgn.SolarA>? = null,
    val solarB: Stamped<FireflyDgn.SolarB>? = null,
    val valves: Map<Int, Stamped<FireflyDgn.ValveStatus>> = emptyMap(),
    val heartbeat: Stamped<FireflyDgn.Heartbeat>? = null,
) {
    /** The link report is sent every 5 s; three missed mean the hub is not talking. */
    private fun linkLive(now: Long) = connected && link != null && now - link.ms < LINK_STALE_MS

    /** The G6 is heard: lights and tanks can be believed. */
    fun g6Ok(now: Long): Boolean = linkLive(now) && link!!.value.g6

    /** The gateway is heard: battery, shore, solar, climate and valves can be believed. */
    fun gatewayOk(now: Long): Boolean = linkLive(now) && link!!.value.gateway

    private fun <T> Stamped<T>?.live(now: Long, maxAge: Long = READING_STALE_MS): T? =
        if (this != null && gatewayOk(now) && now - ms < maxAge) value else null

    fun light(def: LightDef, now: Long): LightView? {
        if (!g6Ok(now)) return null
        val levels = def.instances.mapNotNull { lights[it] }
        if (levels.isEmpty()) return null
        val on = levels.any { it.on }
        return LightView(on, levels.maxOf { it.level } * 100 / 200)
    }

    /** Inside lights on now, or null until any has reported (then "none on" would be a guess). */
    fun insideOn(now: Long): Int? {
        if (!g6Ok(now)) return null
        val inside = catalog.filter { it.inside }
        if (inside.none { d -> d.instances.any { it in lights } }) return null
        return inside.count { d -> d.instances.any { lights[it]?.on == true } }
    }

    fun tank(instance: Int, now: Long): Int? = if (g6Ok(now)) tanks[instance] else null

    fun hvacZone(zone: Int, now: Long): FireflyDgn.HvacStatus? =
        hvac[zone].live(now)?.takeIf { it.present && it.fresh }

    fun pack(n: Int, now: Long): FireflyDgn.BattPack? = packs[n].live(now)?.takeIf { it.online && !it.volts.isNaN() }
    fun packDetail(n: Int, now: Long): FireflyDgn.PackDetail? = packDetail[n].live(now, DETAIL_STALE_MS)
    fun bankA(now: Long): FireflyDgn.BankA? = bankA.live(now)?.takeIf { it.packsOnline > 0 }
    fun bankB(now: Long): FireflyDgn.BankB? = bankB.live(now)

    /** Shore lines shown: a 30 A pedestal reports one line, and line 2 is then hidden. */
    fun shoreLines(now: Long): List<FireflyDgn.ShoreLine> {
        val count = pedestal.live(now, DETAIL_STALE_MS)?.lineCount ?: if (shore.containsKey(1)) 2 else 1
        return (0 until count.coerceIn(1, 2)).mapNotNull { shore[it].live(now, SHORE_STALE_MS) }
    }

    fun pedestal(now: Long): FireflyDgn.ShorePedestal? = pedestal.live(now, DETAIL_STALE_MS)
    fun solarA(now: Long): FireflyDgn.SolarA? = solarA.live(now)?.takeIf { it.online }
    fun solarB(now: Long): FireflyDgn.SolarB? = if (solarA(now) != null) solarB.live(now) else null
    fun heartbeat(now: Long): FireflyDgn.Heartbeat? = heartbeat.live(now)

    companion object {
        const val LINK_STALE_MS = 15_000L
        const val READING_STALE_MS = 30_000L
        const val SHORE_STALE_MS = 20_000L
        const val DETAIL_STALE_MS = 60_000L
    }
}

/**
 * Folds status messages into a [CoachState]. Pure Kotlin; the BLE layer and the demo
 * coach both feed it the same bytes.
 */
class CoachStore(private val demo: Boolean = false) {
    var state = CoachState(demo = demo)
        private set

    private val catalogParts = sortedMapOf<Int, LightDef>()
    private var catalogCount = 0

    /** A new signed-in connection: forget everything; the hub sends a fresh snapshot. */
    fun connected() {
        catalogParts.clear()
        catalogCount = 0
        state = CoachState(connected = true, demo = demo)
    }

    fun disconnected() {
        state = state.copy(connected = false)
    }

    fun apply(raw: ByteArray, now: Long): Boolean {
        val s = PhoneLink.decodeStatus(raw) ?: return false
        apply(s, now)
        return true
    }

    fun apply(s: PhoneLink.Status, now: Long) {
        state = when (s) {
            is PhoneLink.Status.Catalog -> {
                if (s.count != catalogCount) {
                    catalogParts.clear()
                    catalogCount = s.count
                }
                catalogParts[s.index] = LightDef(s.index, s.instances, s.inside, s.name)
                state.copy(catalog = catalogParts.values.toList())
            }
            is PhoneLink.Status.Light -> state.copy(lights = state.lights + (s.instance to LightLevel(s.level, s.on)))
            is PhoneLink.Status.Tank -> {
                val t = FireflyDgn.decodeTank(s.data) ?: return
                state.copy(tanks = state.tanks + (t.instance to t.percent))
            }
            is PhoneLink.Status.Link -> state.copy(link = Stamped(s, now))
            is PhoneLink.Status.Dgn -> applyDgn(s.dgn, s.data, now) ?: return
        }
    }

    private fun applyDgn(dgn: Int, d: ByteArray, now: Long): CoachState? {
        val st = state
        return when (dgn) {
            FireflyDgn.HVAC_STATUS -> FireflyDgn.decodeHvacStatus(d)?.let { st.copy(hvac = st.hvac + (it.zone to Stamped(it, now))) }
            FireflyDgn.BATT_PACK1, FireflyDgn.BATT_PACK2, FireflyDgn.BATT_PACK3 ->
                FireflyDgn.decodeBattPack(d)?.takeIf { FireflyDgn.packFromDgn(dgn) == it.pack }
                    ?.let { st.copy(packs = st.packs + (it.pack to Stamped(it, now))) }
            FireflyDgn.PACK_DETAIL -> FireflyDgn.decodePackDetail(d)?.let { st.copy(packDetail = st.packDetail + (it.pack to Stamped(it, now))) }
            FireflyDgn.BANK_A -> FireflyDgn.decodeBankA(d)?.let { st.copy(bankA = Stamped(it, now)) }
            FireflyDgn.BANK_B -> FireflyDgn.decodeBankB(d)?.let { st.copy(bankB = Stamped(it, now)) }
            FireflyDgn.SHORE_LINE -> FireflyDgn.decodeShoreLine(d)?.let { st.copy(shore = st.shore + (it.line to Stamped(it, now))) }
            FireflyDgn.SHORE_PEDESTAL -> FireflyDgn.decodeShorePedestal(d)?.let { st.copy(pedestal = Stamped(it, now)) }
            FireflyDgn.SOLAR_A -> FireflyDgn.decodeSolarA(d)?.let { st.copy(solarA = Stamped(it, now)) }
            FireflyDgn.SOLAR_B -> FireflyDgn.decodeSolarB(d)?.let { st.copy(solarB = Stamped(it, now)) }
            FireflyDgn.VALVE_STATUS -> FireflyDgn.decodeValveStatus(d)?.let { st.copy(valves = st.valves + (it.valve to Stamped(it, now))) }
            FireflyDgn.GW_HEARTBEAT -> FireflyDgn.decodeHeartbeat(d)?.let { st.copy(heartbeat = Stamped(it, now)) }
            else -> null   // extras and the two commands: not shown
        }
    }
}
