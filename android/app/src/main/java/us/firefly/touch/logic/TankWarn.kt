package us.firefly.touch.logic

import us.firefly.touch.protocol.FireflyDgn

/**
 * The panels' tank-warning rule (main/ui/ui_tabs.c tanks_update, CLAUDE.md "Header"),
 * one copy for the header, the TANKS tab and the bars: grey and black warn orange from
 * 80 %, red from 89 %; fresh never warns. The fuller of grey and black is the one
 * reported; black only when strictly fuller. An open valve outranks any level.
 */
object TankWarn {
    const val WARN_PCT = 80
    const val FULL_PCT = 89

    enum class Level { NORMAL, WARN, FULL }

    data class Fuller(val name: String, val pct: Int) {
        val level: Level get() = levelOf(pct)
    }

    fun levelOf(pct: Int): Level = when {
        pct >= FULL_PCT -> Level.FULL
        pct >= WARN_PCT -> Level.WARN
        else -> Level.NORMAL
    }

    fun level(instance: Int, pct: Int?): Level =
        if (instance == FireflyDgn.TANK_FRESH || pct == null) Level.NORMAL else levelOf(pct)

    fun fuller(s: CoachState, now: Long): Fuller? {
        val grey = s.tank(FireflyDgn.TANK_GREY, now)
        val black = s.tank(FireflyDgn.TANK_BLACK, now)
        return when {
            black != null && (grey == null || black > grey) -> Fuller("Black", black)
            grey != null -> Fuller("Grey", grey)
            else -> null
        }
    }

    /** The TANKS tab's value: an open valve first, as on the 4.3" panels. null = "--". */
    fun tab(s: CoachState, greyOpen: Boolean, blackOpen: Boolean, now: Long): Pair<String, Level>? = when {
        greyOpen && blackOpen -> "Both OPEN" to Level.FULL
        greyOpen -> "Grey OPEN" to Level.FULL
        blackOpen -> "Black OPEN" to Level.FULL
        else -> fuller(s, now)?.let { "${it.name} ${it.pct}%" to it.level }
    }
}
