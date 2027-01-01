package us.firefly.touch.protocol

import java.util.UUID
import javax.crypto.Mac
import javax.crypto.spec.SecretKeySpec

/**
 * The Bluetooth messages between the services hub and this app: a Kotlin copy of
 * components/phone_link (phone_link.h / phone_link.c), spec docs/SPEC-phone-app.md §5.
 *
 * Each message is a 1-byte type and a fixed-length payload, little-endian. Decoders
 * accept exactly the right length and nothing else, like the C ones.
 */
object PhoneLink {
    const val PROTOCOL_VERSION = 1
    const val SECRET_LEN = 32
    const val CHALLENGE_LEN = 16
    const val ANSWER_LEN = 32
    const val NAME_MAX = 20
    const val HUB_NAME = "firefly-hub"

    private fun uuid(last: Int): UUID =
        UUID.fromString("a6fda8e7-82bf-4256-a7e8-2ed806b9aa%02x".format(last))

    val SERVICE: UUID = uuid(0x66)
    val INFO: UUID = uuid(0x67)
    val SESSION: UUID = uuid(0x68)
    val COMMAND: UUID = uuid(0x69)
    val STATUS: UUID = uuid(0x6A)
    val CCCD: UUID = UUID.fromString("00002902-0000-1000-8000-00805f9b34fb")

    // Session (characteristic `session`).
    const val SES_HELLO = 0x01
    const val SES_SET_SECRET = 0x02
    const val SES_ANSWER = 0x03
    const val SES_CHALLENGE = 0x81
    const val SES_RESULT = 0x82

    const val ROLE_PHONE = 1

    // Status (characteristic `status`).
    const val MSG_CATALOG = 0x41
    const val MSG_LIGHT = 0x42
    const val MSG_TANK = 0x43
    const val MSG_DGN = 0x44
    const val MSG_LINK = 0x45

    const val LINK_G6 = 0x01
    const val LINK_GATEWAY = 0x02
    const val LINK_UPDATES = 0x04

    // Commands (characteristic `command`).
    const val CMD_DIMMER = 0x21
    const val CMD_SWEEP = 0x22
    const val CMD_HVAC = 0x23
    const val CMD_TIME = 0x24
    const val CMD_POWER = 0x25

    /**
     * Hub v2.17: "send me everything now". One byte, no argument. The hub streams
     * nothing until it gets this, because an OS can keep a status subscription from
     * an earlier run and never write the CCCD again. Sent after every sign-in, right
     * after subscribing to `status`.
     */
    const val CMD_SYNC = 0x26

    /** The hub's answers to a session write (pl_result_t). */
    enum class Result(val code: Int) {
        OK(0), WRONG(1), NEED_SECRET(2), PAIR_AGAIN(3), REFUSED(4), LAPTOP_OK(5), OLD_PROTOCOL(6);

        companion object {
            fun of(code: Int): Result? = entries.firstOrNull { it.code == code }
        }
    }

    enum class DimAction(val code: Int) { SET(0), ON(1), OFF(2), UP(3), DOWN(4), STOP(5) }

    /** Transmit powers the hub accepts; the app offers NORMAL and STRONG. */
    val POWER_STEPS = setOf(3, 6, 9, 12, 15, 18, 20)
    const val POWER_NORMAL = 9
    const val POWER_STRONG = 20

    // ------------------------------------------------------------ session --

    fun hello(): ByteArray = byteArrayOf(SES_HELLO.toByte(), PROTOCOL_VERSION.toByte(), ROLE_PHONE.toByte())

    fun setSecret(secret: ByteArray): ByteArray {
        require(secret.size == SECRET_LEN)
        return byteArrayOf(SES_SET_SECRET.toByte()) + secret
    }

    /** pl_answer: HMAC-SHA256(secret, "firefly-phone-answer" || challenge). */
    fun answer(secret: ByteArray, challenge: ByteArray): ByteArray {
        require(secret.size == SECRET_LEN && challenge.size == CHALLENGE_LEN)
        val mac = Mac.getInstance("HmacSHA256")
        mac.init(SecretKeySpec(secret, "HmacSHA256"))
        mac.update("firefly-phone-answer".toByteArray(Charsets.US_ASCII))
        mac.update(challenge)
        return mac.doFinal()
    }

    fun answerMessage(secret: ByteArray, challenge: ByteArray): ByteArray =
        byteArrayOf(SES_ANSWER.toByte()) + answer(secret, challenge)

    sealed interface Session {
        data class Challenge(val bytes: ByteArray) : Session {
            override fun equals(other: Any?) = other is Challenge && bytes.contentEquals(other.bytes)
            override fun hashCode() = bytes.contentHashCode()
        }
        data class Reply(val result: Result?, val raw: Int) : Session
    }

    fun decodeSession(m: ByteArray): Session? = when {
        m.size == 1 + CHALLENGE_LEN && m.u(0) == SES_CHALLENGE -> Session.Challenge(m.copyOfRange(1, m.size))
        m.size == 2 && m.u(0) == SES_RESULT -> Session.Reply(Result.of(m.u(1)), m.u(1))
        else -> null
    }

    // ------------------------------------------------------------- status --

    sealed interface Status {
        data class Catalog(
            val index: Int,
            val count: Int,
            val instances: List<Int>,
            val inside: Boolean,
            val name: String,
        ) : Status

        data class Light(val instance: Int, val level: Int, val on: Boolean) : Status

        /** The TANK_STATUS 8 bytes (DGN 1FFB7). */
        data class Tank(val data: ByteArray) : Status {
            override fun equals(other: Any?) = other is Tank && data.contentEquals(other.data)
            override fun hashCode() = data.contentHashCode()
        }

        /** One frame of the 0FFC0-0FFCF block: dgn is the full DGN number. */
        data class Dgn(val dgn: Int, val data: ByteArray) : Status {
            override fun equals(other: Any?) = other is Dgn && dgn == other.dgn && data.contentEquals(other.data)
            override fun hashCode() = 31 * dgn + data.contentHashCode()
        }

        data class Link(val flags: Int, val major: Int, val minor: Int, val dbm: Int) : Status {
            val g6: Boolean get() = flags and LINK_G6 != 0
            val gateway: Boolean get() = flags and LINK_GATEWAY != 0
            val updates: Boolean get() = flags and LINK_UPDATES != 0
        }
    }

    /** One status notification; null for anything short, long or unknown. */
    fun decodeStatus(m: ByteArray): Status? {
        if (m.isEmpty()) return null
        return when (m.u(0)) {
            MSG_CATALOG -> {
                if (m.size < 7) return null
                val n = m.u(6)
                if (n > NAME_MAX || m.size != 7 + n) return null
                val inst = listOf(m.u(3), m.u(4)).filter { it != 0 }
                if (inst.isEmpty() || m.u(1) >= m.u(2)) return null
                Status.Catalog(m.u(1), m.u(2), inst, m.u(5) != 0, String(m, 7, n, Charsets.UTF_8))
            }
            MSG_LIGHT -> if (m.size == 4) Status.Light(m.u(1), m.u(2), m.u(3) != 0) else null
            MSG_TANK -> if (m.size == 9) Status.Tank(m.copyOfRange(1, 9)) else null
            MSG_DGN -> if (m.size == 10 && m.u(1) in 0xC0..0xCF) {
                Status.Dgn(0x0FF00 or m.u(1), m.copyOfRange(2, 10))
            } else null
            MSG_LINK -> if (m.size == 5) Status.Link(m.u(1), m.u(2), m.u(3), m[4].toInt()) else null
            else -> null
        }
    }

    // ----------------------------------------------------------- commands --

    fun dimmer(instance: Int, action: DimAction, level: Int = 0): ByteArray {
        require(instance in 1..255 && level in 0..200)
        return byteArrayOf(CMD_DIMMER.toByte(), instance.toByte(), action.code.toByte(), level.toByte())
    }

    fun sweep(on: Boolean): ByteArray = byteArrayOf(CMD_SWEEP.toByte(), if (on) 1 else 0)

    /** The 0FFCA payload as the command: [zone, op, arg, FF x5]. */
    fun hvac(zone: Int, op: Int, arg: Int): ByteArray =
        byteArrayOf(CMD_HVAC.toByte()) + FireflyDgn.encodeHvacCmd(zone, op, arg)

    fun time(unixSeconds: Long, utcOffsetMin: Int): ByteArray {
        require(utcOffsetMin in -14 * 60..14 * 60)
        val u = unixSeconds and 0xFFFFFFFFL
        return byteArrayOf(
            CMD_TIME.toByte(),
            u.toByte(), (u shr 8).toByte(), (u shr 16).toByte(), (u shr 24).toByte(),
            utcOffsetMin.toByte(), (utcOffsetMin shr 8).toByte(),
        )
    }

    fun power(dbm: Int): ByteArray {
        require(dbm in POWER_STEPS)
        return byteArrayOf(CMD_POWER.toByte(), dbm.toByte())
    }

    fun sync(): ByteArray = byteArrayOf(CMD_SYNC.toByte())

    // The hub's side, used by the demo coach and the tests.

    fun encodeCatalog(index: Int, count: Int, inst0: Int, inst1: Int, inside: Boolean, name: String): ByteArray {
        val n = name.toByteArray(Charsets.UTF_8).let { if (it.size > NAME_MAX) it.copyOf(NAME_MAX) else it }
        return byteArrayOf(
            MSG_CATALOG.toByte(), index.toByte(), count.toByte(), inst0.toByte(), inst1.toByte(),
            if (inside) 1 else 0, n.size.toByte(),
        ) + n
    }

    fun encodeLight(instance: Int, level: Int, on: Boolean): ByteArray =
        byteArrayOf(MSG_LIGHT.toByte(), instance.toByte(), level.toByte(), if (on) 1 else 0)

    fun encodeTank(data: ByteArray): ByteArray = byteArrayOf(MSG_TANK.toByte()) + data

    fun encodeDgn(dgn: Int, data: ByteArray): ByteArray =
        byteArrayOf(MSG_DGN.toByte(), (dgn and 0xFF).toByte()) + data

    fun encodeLink(flags: Int, major: Int, minor: Int, dbm: Int): ByteArray =
        byteArrayOf(MSG_LINK.toByte(), flags.toByte(), major.toByte(), minor.toByte(), dbm.toByte())

    /** Decoder for the app's own commands (the demo coach acts on them). */
    sealed interface Command {
        data class Dimmer(val instance: Int, val action: DimAction, val level: Int) : Command
        data class Sweep(val on: Boolean) : Command
        data class Hvac(val zone: Int, val op: Int, val arg: Int) : Command
        data class Time(val unixSeconds: Long, val utcOffsetMin: Int) : Command
        data class Power(val dbm: Int) : Command
        data object Sync : Command
    }

    /** Mirrors pl_decode_command, including its range checks. */
    fun decodeCommand(m: ByteArray): Command? {
        if (m.isEmpty()) return null
        return when (m.u(0)) {
            CMD_DIMMER -> {
                if (m.size != 4 || m.u(1) == 0 || m.u(2) > 5 || m.u(3) > 200) null
                else Command.Dimmer(m.u(1), DimAction.entries[m.u(2)], m.u(3))
            }
            CMD_SWEEP -> if (m.size == 2 && m.u(1) <= 1) Command.Sweep(m.u(1) == 1) else null
            CMD_HVAC -> if (m.size == 9) {
                FireflyDgn.decodeHvacCmd(m.copyOfRange(1, 9))?.let { Command.Hvac(it.zone, it.op, it.arg) }
            } else null
            CMD_TIME -> {
                if (m.size != 7) return null
                val u = m.u(1).toLong() or (m.u(2).toLong() shl 8) or (m.u(3).toLong() shl 16) or
                    (m.u(4).toLong() shl 24)
                val off = (m.u(5) or (m.u(6) shl 8)).toShort().toInt()
                if (off in -14 * 60..14 * 60) Command.Time(u, off) else null
            }
            CMD_POWER -> if (m.size == 2 && m[1].toInt() in POWER_STEPS) Command.Power(m[1].toInt()) else null
            CMD_SYNC -> if (m.size == 1) Command.Sync else null
            else -> null
        }
    }
}

internal fun ByteArray.u(i: Int): Int = this[i].toInt() and 0xFF
