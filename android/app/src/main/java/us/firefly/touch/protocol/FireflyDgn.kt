package us.firefly.touch.protocol

/**
 * This coach's own DGN block 0FFC0-0FFCF: a Kotlin port of the decode side of
 * components/firefly_dgn/firefly_dgn.c, layouts in docs/RVC-CUSTOM-DGNS.md.
 *
 * Same rules as the C: 8-byte frames, little-endian, byte 0 the instance; unsigned
 * all-ones and signed 0x7F / 0x7FFF mean "not available" and decode to NaN (or
 * null); a frame of the wrong length or with an out-of-range instance is refused.
 * Checked against the same vectors as components/firefly_dgn/host_test.
 */
object FireflyDgn {
    const val HVAC_STATUS = 0x0FFC0
    const val HVAC_EXTRAS = 0x0FFC1
    const val BATT_PACK1 = 0x0FFC2
    const val BATT_PACK2 = 0x0FFC3
    const val BATT_PACK3 = 0x0FFC4
    const val BANK_A = 0x0FFC5
    const val SHORE_LINE = 0x0FFC6
    const val SOLAR_A = 0x0FFC7
    const val PACK_DETAIL = 0x0FFC8
    const val BANK_B = 0x0FFC9
    const val HVAC_CMD = 0x0FFCA
    const val SOLAR_B = 0x0FFCB
    const val SHORE_PEDESTAL = 0x0FFCC
    const val VALVE_STATUS = 0x0FFCD
    const val VALVE_CMD = 0x0FFCE
    const val GW_HEARTBEAT = 0x0FFCF

    const val U8_NA = 0xFF
    const val S8_NA = 0x7F
    const val U16_NA = 0xFFFF
    const val S16_NA = 0x7FFF

    // EasyTouch mode numbers (captured on this coach).
    const val MODE_OFF = 0
    const val MODE_FAN = 1
    const val MODE_COOL = 2
    const val MODE_AQUA_HOT = 4
    const val MODE_HEAT = 7
    const val MODE_AUTO = 11

    const val OP_MODE = 0
    const val OP_COOL_SP = 1
    const val OP_HEAT_SP = 2

    const val VALVE_UNKNOWN = 0
    const val VALVE_CLOSED = 1
    const val VALVE_OPEN = 2

    const val BANK_IDLE = 0
    const val BANK_CHARGING = 1
    const val BANK_DISCHARGING = 2

    fun packFromDgn(dgn: Int): Int = if (dgn in BATT_PACK1..BATT_PACK3) dgn - BATT_PACK1 + 1 else 0

    private fun ok(d: ByteArray) = d.size == 8
    private fun u16(d: ByteArray, i: Int) = d.u(i) or (d.u(i + 1) shl 8)
    private fun decU16(raw: Int, step: Double) = if (raw == U16_NA) Double.NaN else raw * step
    private fun decS16(raw: Int, step: Double): Double {
        val s = raw.toShort().toInt()
        return if (s == S16_NA) Double.NaN else s * step
    }
    private fun decTempC(raw: Int) = if (raw == U8_NA) Double.NaN else raw * 0.5 - 40.0
    private fun decTempF(raw: Int) = if (raw == U8_NA) Double.NaN else raw - 40.0
    private fun decHz(raw: Int) = if (raw == U8_NA) Double.NaN else 40.0 + raw * 0.1

    // ----------------------------------------------------------------- HVAC --

    data class HvacStatus(
        val zone: Int, val present: Boolean, val fresh: Boolean, val mode: Int, val currentMode: Int,
        val fan: Int, val insideF: Int?, val coolSpF: Int, val heatSpF: Int,
    )

    fun decodeHvacStatus(d: ByteArray): HvacStatus? {
        if (!ok(d) || d.u(0) > 3) return null
        val inside = d[5].toInt()
        return HvacStatus(
            d.u(0), d.u(1) and 1 != 0, d.u(1) and 2 != 0, d.u(2), d.u(3), d.u(4),
            if (inside == S8_NA) null else inside, d.u(6), d.u(7),
        )
    }

    data class HvacExtras(
        val zone: Int, val autoHeatSpF: Int, val autoCoolSpF: Int, val ageS: Int,
        val fanOnly: Int, val coolFan: Int, val heatFan: Int, val autoFan: Int,
    )

    fun decodeHvacExtras(d: ByteArray): HvacExtras? {
        if (!ok(d) || d.u(0) > 3) return null
        return HvacExtras(d.u(0), d.u(1), d.u(2), d.u(3), d.u(4), d.u(5), d.u(6), d.u(7))
    }

    data class HvacCmd(val zone: Int, val op: Int, val arg: Int)

    fun encodeHvacCmd(zone: Int, op: Int, arg: Int): ByteArray {
        val b = ByteArray(8) { 0xFF.toByte() }
        b[0] = zone.toByte(); b[1] = op.toByte(); b[2] = arg.toByte()
        return b
    }

    fun decodeHvacCmd(d: ByteArray): HvacCmd? {
        if (!ok(d) || d.u(0) > 3 || d.u(1) > 8) return null
        return HvacCmd(d.u(0), d.u(1), d.u(2))
    }

    // -------------------------------------------------------------- Battery --

    data class BattPack(
        val pack: Int, val online: Boolean, val tempsValid: Boolean, val socPct: Int?,
        val volts: Double, val amps: Double,
    )

    fun decodeBattPack(d: ByteArray): BattPack? {
        if (!ok(d) || d.u(0) !in 1..3) return null
        return BattPack(
            d.u(0), d.u(1) and 1 != 0, d.u(1) and 2 != 0, d.u(2).takeIf { it != U8_NA },
            decU16(u16(d, 3), 0.01), decS16(u16(d, 5), 0.1),
        )
    }

    data class PackDetail(val pack: Int, val residualAh: Double, val fullAh: Double, val tempMinC: Double, val tempMaxC: Double)

    fun decodePackDetail(d: ByteArray): PackDetail? {
        if (!ok(d) || d.u(0) !in 1..3) return null
        return PackDetail(d.u(0), decU16(u16(d, 1), 0.1), decU16(u16(d, 3), 0.1), decTempC(d.u(5)), decTempC(d.u(6)))
    }

    data class BankA(val bank: Int, val packsConfigured: Int, val packsOnline: Int, val socPct: Int?, val volts: Double, val amps: Double)

    fun decodeBankA(d: ByteArray): BankA? {
        if (!ok(d) || d.u(0) == 0 || d.u(0) == U8_NA) return null
        return BankA(
            d.u(0), d.u(1) shr 4, d.u(1) and 0x0F, d.u(2).takeIf { it != U8_NA },
            decU16(u16(d, 3), 0.01), decS16(u16(d, 5), 0.1),
        )
    }

    data class BankB(val bank: Int, val watts: Double, val minutesLeft: Int?, val tempHighC: Double, val tempLowC: Double, val state: Int)

    fun decodeBankB(d: ByteArray): BankB? {
        if (!ok(d) || d.u(0) == 0 || d.u(0) == U8_NA) return null
        return BankB(
            d.u(0), decS16(u16(d, 1), 1.0), u16(d, 3).takeIf { it != U16_NA },
            decTempC(d.u(5)), decTempC(d.u(6)), d.u(7),
        )
    }

    // ---------------------------------------------------------------- Shore --

    data class ShoreLine(val line: Int, val volts: Double, val amps: Double, val watts: Double, val hz: Double)

    fun decodeShoreLine(d: ByteArray): ShoreLine? {
        if (!ok(d) || d.u(0) > 1) return null
        return ShoreLine(d.u(0), decU16(u16(d, 1), 0.1), decU16(u16(d, 3), 0.1), decU16(u16(d, 5), 1.0), decHz(d.u(7)))
    }

    data class ShorePedestal(val lineCount: Int, val errorCode: Int)

    fun decodeShorePedestal(d: ByteArray): ShorePedestal? {
        if (!ok(d) || d.u(0) != 0) return null
        return ShorePedestal(d.u(1), d.u(2))
    }

    // ---------------------------------------------------------------- Solar --

    data class SolarA(val controller: Int, val online: Boolean, val chargeState: Int, val batterySocPct: Int?, val batteryVolts: Double, val pvVolts: Double)

    fun decodeSolarA(d: ByteArray): SolarA? {
        if (!ok(d) || d.u(0) == 0 || d.u(0) == U8_NA) return null
        return SolarA(
            d.u(0), d.u(1) and 1 != 0, d.u(2), d.u(3).takeIf { it != U8_NA },
            decU16(u16(d, 4), 0.01), decU16(u16(d, 6), 0.01),
        )
    }

    data class SolarB(val controller: Int, val pvAmps: Double, val pvWatts: Double, val controllerTempF: Double, val batteryTempF: Double)

    fun decodeSolarB(d: ByteArray): SolarB? {
        if (!ok(d) || d.u(0) == 0 || d.u(0) == U8_NA) return null
        return SolarB(d.u(0), decU16(u16(d, 1), 0.01), decU16(u16(d, 3), 1.0), decTempF(d.u(5)), decTempF(d.u(6)))
    }

    // --------------------------------------------------------------- Valves --

    data class ValveStatus(val valve: Int, val position: Int, val ageS: Int, val nodeFresh: Boolean)

    fun decodeValveStatus(d: ByteArray): ValveStatus? {
        if (!ok(d) || d.u(0) > 1) return null
        val pos = if (d.u(1) > VALVE_OPEN) VALVE_UNKNOWN else d.u(1)
        return ValveStatus(d.u(0), pos, d.u(2), d.u(3) and 1 != 0)
    }

    // ------------------------------------------------------------ Heartbeat --

    data class Heartbeat(val gatewayId: Int, val fwMajor: Int, val fwMinor: Int, val uptimeMin: Int, val links: Int, val health: Int)

    fun decodeHeartbeat(d: ByteArray): Heartbeat? {
        if (!ok(d) || d.u(0) == U8_NA) return null
        return Heartbeat(d.u(0), d.u(1), d.u(2), u16(d, 3), d.u(5), d.u(6))
    }

    // ----------------------------------------------- TANK_STATUS (1FFB7) ----

    /** rvc_decode_tank_status: percent = relative * 100 / resolution, capped at 100. */
    data class Tank(val instance: Int, val percent: Int?)

    fun decodeTank(d: ByteArray): Tank? {
        if (d.size < 3) return null
        val rel = d.u(1)
        val res = d.u(2)
        val pct = if (rel == 0xFF || res == 0) null else minOf(100, rel * 100 / res)
        return Tank(d.u(0), pct)
    }

    const val TANK_FRESH = 0
    const val TANK_BLACK = 1
    const val TANK_GREY = 2
}
