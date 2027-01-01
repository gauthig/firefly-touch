package us.firefly.touch.ui

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.waitForUpOrCancellation
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.grid.GridCells
import androidx.compose.foundation.lazy.grid.GridItemSpan
import androidx.compose.foundation.lazy.grid.LazyVerticalGrid
import androidx.compose.foundation.lazy.grid.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Switch
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.pulltorefresh.PullToRefreshBox
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.input.pointer.PointerInputChange
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.onClick
import androidx.compose.ui.semantics.onLongClick
import androidx.compose.ui.semantics.role
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.stateDescription
import us.firefly.touch.Section
import us.firefly.touch.logic.CoachControl
import us.firefly.touch.logic.TankWarn
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalViewConfiguration
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlinx.coroutines.withTimeoutOrNull
import us.firefly.touch.CoachViewModel
import us.firefly.touch.UiModel
import us.firefly.touch.ZoneView
import us.firefly.touch.logic.LightDef
import us.firefly.touch.logic.ValveTap
import us.firefly.touch.protocol.FireflyDgn
import us.firefly.touch.protocol.PhoneLink

/** Zone names as the panels show them. TODO: not in the hub's catalog yet (spec goal 5). */
val ZONE_NAMES = listOf("FRONT", "MIDDLE", "REAR")

// ------------------------------------------------------------------ lights --

@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun LightsScreen(m: UiModel, vm: CoachViewModel, modifier: Modifier = Modifier) {
    val cat = m.coach.catalog
    val on = m.coach.insideOn(m.now)
    PullToRefreshBox(isRefreshing = false, onRefresh = { vm.resync() }, modifier = modifier.fillMaxSize()) {
        LazyVerticalGrid(
            GridCells.Adaptive(150.dp), Modifier.fillMaxSize().padding(10.dp),
            horizontalArrangement = Arrangement.spacedBy(10.dp), verticalArrangement = Arrangement.spacedBy(10.dp),
        ) {
            item(span = { GridItemSpan(maxLineSpan) }) {
                Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                    Column(Modifier.weight(1f)) {
                        Txt(on?.let { "$it on" } ?: NA, Fx.White, 22.sp, FontWeight.Medium)
                        Cap("inside lights", Fx.Lights)
                    }
                    Btn("ALL ON", Modifier.weight(1f), enabled = on != null) { vm.allLights(true) }
                    Btn("ALL OFF", Modifier.weight(1f), enabled = on != null) { vm.allLights(false) }
                }
            }
            if (cat.isEmpty()) {
                item(span = { GridItemSpan(maxLineSpan) }) {
                    Txt(
                        if (m.catalogStalled) "Couldn't load the light list. Pull down to retry."
                        else "Waiting for the light list from the coach...",
                        if (m.catalogStalled) Fx.Warn else Fx.Dim,
                    )
                }
            }
            listOf(true to "INSIDE", false to "OUTSIDE").forEach { (inside, title) ->
                val defs = cat.filter { it.inside == inside }
                if (defs.isNotEmpty()) {
                    item(span = { GridItemSpan(maxLineSpan) }) { Cap(title, if (inside) Fx.Lights else Fx.Outside) }
                    items(defs, key = { it.index }) { d -> LightTile(d, m, vm) }
                }
            }
        }
    }
}

/** How a tap or hold came out, after the long-press time or the finger, whichever first. */
private class Outcome(val up: PointerInputChange?)

@Composable
fun LightTile(d: LightDef, m: UiModel, vm: CoachViewModel) {
    val v = m.coach.light(d, m.now)
    val lit = v?.on == true
    val cmd = m.lightCmd[d.index] ?: CoachControl.Cmd.NONE
    val ramping = m.rampingIndex == d.index
    val longPress = LocalViewConfiguration.current.longPressTimeoutMillis
    val haptic = LocalHapticFeedback.current
    var pressed by remember { mutableStateOf(false) }
    val state = when {
        v == null -> NA
        v.on -> "${v.percent}%"
        else -> "Off"
    }
    val bg = if (lit) Fx.LitBg else Fx.Card
    Column(
        Modifier
            .fillMaxWidth()
            .heightIn(min = 96.dp)
            .clip(RoundedCornerShape(14.dp))
            .background(if (pressed) bg.pressed() else bg)
            .semantics(mergeDescendants = true) {
                role = Role.Button
                stateDescription = if (v == null) "not known" else if (v.on) "on, ${v.percent} percent" else "off"
                onClick(label = if (lit) "Turn off" else "Turn on") { vm.tapLight(d); true }
                onLongClick(label = if (ramping) "Stop dimming" else "Dim or brighten") { vm.holdToggle(d); true }
            }
            .pointerInput(d.index) {
                // Tap toggles. A hold ramps ONLY once the long-press time has really
                // passed with the finger still down; a scroll or cancel sends nothing.
                // Whatever ends the hold (lift, scroll, leaving the screen), STOP goes out.
                awaitEachGesture {
                    awaitFirstDown()
                    pressed = true
                    try {
                        val r = withTimeoutOrNull(longPress) { Outcome(waitForUpOrCancellation()) }
                        when {
                            r == null -> {
                                if (vm.holdStart(d)) {
                                    haptic.performHapticFeedback(HapticFeedbackType.LongPress)
                                    try {
                                        waitForUpOrCancellation()
                                    } finally {
                                        vm.holdEnd(d)
                                    }
                                } else {
                                    waitForUpOrCancellation()
                                    vm.notice(CoachViewModel.NOT_CONNECTED)
                                }
                            }
                            r.up != null -> vm.tapLight(d)
                            else -> Unit   // cancelled (the grid scrolled): nothing
                        }
                    } finally {
                        pressed = false
                    }
                }
            }
            .padding(14.dp),
        verticalArrangement = Arrangement.spacedBy(4.dp),
    ) {
        val fg = if (lit) Fx.LitText else Fx.White
        Txt(d.name, fg, 18.sp, FontWeight.Medium)
        Txt(
            when (cmd) {
                CoachControl.Cmd.WAITING -> "$state …"
                CoachControl.Cmd.NO_ANSWER -> "$state · No answer"
                CoachControl.Cmd.NONE -> if (ramping) "$state · dimming" else state
            },
            if (cmd == CoachControl.Cmd.NO_ANSWER) Fx.Err else if (lit) Fx.LitText else Fx.Cap, 15.sp,
        )
        if (lit) {
            Box(Modifier.fillMaxWidth().height(6.dp).clip(RoundedCornerShape(3.dp)).background(Color(0x33B86E00))) {
                Box(Modifier.fillMaxWidth(v!!.percent / 100f).fillMaxHeight().clip(RoundedCornerShape(3.dp)).background(Fx.LitBar))
            }
        }
    }
}

// ------------------------------------------------------------------- tanks --

private val TANKS = listOf(
    Triple(FireflyDgn.TANK_FRESH, "FRESH", Fx.Fresh),
    Triple(FireflyDgn.TANK_GREY, "GREY", Fx.Grey),
    Triple(FireflyDgn.TANK_BLACK, "BLACK", Fx.Black),
)

@Composable
fun TankBars(m: UiModel, modifier: Modifier = Modifier, barHeight: Int = 220) {
    Row(modifier, horizontalArrangement = Arrangement.spacedBy(10.dp)) {
        TANKS.forEach { (inst, name, color) ->
            val pct = m.coach.tank(inst, m.now)
            Card(Modifier.weight(1f)) {
                Txt(name, color, 16.sp, FontWeight.Medium, Modifier.align(Alignment.CenterHorizontally))
                Txt(
                    pct.pct(), if (pct == null) Fx.Na else tankColor(TankWarn.level(inst, pct)), 24.sp, FontWeight.Medium,
                    Modifier.align(Alignment.CenterHorizontally),
                )
                Box(
                    Modifier.fillMaxWidth().height(barHeight.dp).clip(RoundedCornerShape(10.dp)).background(Fx.Well)
                        .border(2.dp, Fx.Track, RoundedCornerShape(10.dp)).padding(5.dp),
                    contentAlignment = Alignment.BottomCenter,
                ) {
                    if (pct != null) {
                        Box(Modifier.fillMaxWidth().fillMaxHeight(pct / 100f).clip(RoundedCornerShape(7.dp)).background(color))
                    }
                }
            }
        }
    }
}

@Composable
fun TanksScreen(m: UiModel, modifier: Modifier = Modifier) {
    Column(modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(10.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
        TankBars(m, Modifier.fillMaxWidth())
        Cap("Dump valves", Fx.Cap)
        Row(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
            m.valves.forEach { v -> ValveCard(v, Modifier.weight(1f)) }
        }
        // Valve commands wait for the hub's one-time token (spec §5.4); ValveTap.kt keeps
        // the panels' tap rules for then.
        Txt("To open or close, use a wall panel (TANKS).", Fx.Cap, 14.sp)
    }
}

/**
 * Position only. An open valve is red-outlined; one that was open when the status
 * stopped stays "OPEN (no status)" until a closed reading arrives.
 */
@Composable
fun ValveCard(v: CoachControl.Valve, modifier: Modifier = Modifier) {
    data class Look(val text: String, val bg: Color, val fg: Color, val border: Color?)
    val look = when {
        v.notClosed && v.stale -> Look("OPEN (no status)", Fx.Card2, Fx.Err, Fx.Err)
        v.position == ValveTap.POS_CLOSED -> Look("CLOSED", Fx.OkBg, Fx.OkText, null)
        v.position == ValveTap.POS_OPEN -> Look("OPEN", Fx.Card2, Fx.Err, Fx.Err)
        v.position == ValveTap.POS_FAULT -> Look("NOT CLOSED", Fx.Card2, Fx.Err, Fx.Err)
        v.position == ValveTap.POS_OFFLINE -> Look("OFFLINE", Fx.Warn, Fx.Ink, null)
        else -> Look("NO STATUS", Fx.Card2, Fx.Cap, null)
    }
    val open = look.border != null
    Card(modifier.let { if (open) it.border(2.dp, Fx.Err, RoundedCornerShape(14.dp)) else it }) {
        Txt(valveName(v.valve), Fx.White, 18.sp, FontWeight.Medium)
        Chip(look.text, look.bg, look.fg, look.border)
    }
}

// ----------------------------------------------------------------- climate --

@Composable
fun ClimateScreen(m: UiModel, vm: CoachViewModel, modifier: Modifier = Modifier) {
    Column(modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(10.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
        m.zones.forEach { z -> ZoneCard(z, vm) }
        Row(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
            val any = m.zones.any { it.valid }
            Btn("ALL COOL", Modifier.weight(1f), enabled = any) { vm.pickModeAll(FireflyDgn.MODE_COOL) }
            Btn("ALL AQUA", Modifier.weight(1f), enabled = any) { vm.pickModeAll(FireflyDgn.MODE_AQUA_HOT) }
            Btn("ALL OFF", Modifier.weight(1f), enabled = any) { vm.pickModeAll(FireflyDgn.MODE_OFF) }
        }
    }
}

fun modeColor(mode: Int): Color = when (mode) {
    FireflyDgn.MODE_COOL -> Fx.Fresh
    FireflyDgn.MODE_HEAT -> Fx.Heat
    FireflyDgn.MODE_AQUA_HOT -> Fx.Aqua
    FireflyDgn.MODE_FAN -> Fx.Power
    else -> Fx.Cap
}

@Composable
fun ZoneCard(z: ZoneView, vm: CoachViewModel) {
    Row(Modifier.fillMaxWidth().clip(RoundedCornerShape(14.dp)).background(Fx.Card)) {
        Box(Modifier.width(6.dp).heightIn(min = 120.dp).background(if (z.valid) modeColor(z.mode) else Fx.Na))
        Column(Modifier.padding(12.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                Txt(ZONE_NAMES.getOrElse(z.zone) { "ZONE ${z.zone + 1}" }, Fx.White, 18.sp, FontWeight.Medium)
                Spacer(Modifier.weight(1f))
                if (z.valid) {
                    Chip(
                        when (z.running) { 2 -> "COOLING"; 4 -> "HEATING"; else -> "IDLE" },
                        Fx.Card2, Fx.Cap,
                    )
                }
            }
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                Txt(z.insideF?.let { "$it°" } ?: NA, Fx.White, 44.sp, FontWeight.Light, Modifier.weight(1f))
                val sp = z.setpoint
                Btn("−", Modifier.size(56.dp), enabled = z.valid && sp != null) { vm.bump(z.zone, -1) }
                Column(horizontalAlignment = Alignment.CenterHorizontally) {
                    Cap("set to")
                    Txt(if (!z.valid) NA else sp?.let { "$it°" } ?: "—", if (z.pending) Fx.Pend else Fx.White, 24.sp)
                }
                Btn("+", Modifier.size(56.dp), enabled = z.valid && sp != null) { vm.bump(z.zone, +1) }
            }
            CoachViewModel.MODE_ROWS.forEach { row ->
                Row(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                    row.forEach { (mode, name) ->
                        val sel = z.valid && z.mode == mode
                        Btn(
                            name, Modifier.weight(1f), enabled = z.valid,
                            bg = if (sel) (if (z.modePending) Fx.Pend else modeColor(mode)) else Fx.Btn,
                            fg = if (sel) Fx.Ink else Fx.White,
                        ) { vm.pickMode(z.zone, mode) }
                    }
                }
            }
            if (z.valid && z.mode == FireflyDgn.MODE_AUTO) Txt("AUTO (set on the thermostat)", Fx.Cap, 13.sp)
        }
    }
}

// ------------------------------------------------------------------- power --

@Composable
fun BatteryRing(soc: Int?, packsOnline: Int?, packsConfigured: Int?, modifier: Modifier = Modifier) {
    Box(modifier.size(150.dp), contentAlignment = Alignment.Center) {
        Canvas(Modifier.fillMaxSize().padding(8.dp)) {
            val stroke = Stroke(width = 16.dp.toPx(), cap = StrokeCap.Round)
            val inset = 8.dp.toPx()
            val arcSize = Size(size.width - 2 * inset, size.height - 2 * inset)
            drawArc(Fx.Track, 0f, 360f, false, Offset(inset, inset), arcSize, style = stroke)
            if (soc != null) {
                val c = when { soc < 20 -> Fx.Err; soc < 50 -> Fx.Warn; else -> Fx.Power }
                drawArc(c, -90f, 360f * soc / 100f, false, Offset(inset, inset), arcSize, style = stroke)
            }
        }
        Column(horizontalAlignment = Alignment.CenterHorizontally) {
            Txt(soc.pct(), Fx.White, 28.sp, FontWeight.Medium)
            Txt(if (packsOnline != null) "BATTERY $packsOnline of $packsConfigured" else "BATTERY", Fx.Cap, 11.sp)
        }
    }
}

@Composable
fun PowerScreen(m: UiModel, modifier: Modifier = Modifier) {
    val now = m.now
    val c = m.coach
    val a = c.bankA(now)
    val b = c.bankB(now)
    Column(modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(10.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
        Card(Modifier.fillMaxWidth()) {
            Cap("Battery bank", Fx.Power)
            Row(verticalAlignment = Alignment.CenterVertically) {
                BatteryRing(a?.socPct, a?.packsOnline, a?.packsConfigured)
                Spacer(Modifier.width(12.dp))
                Column(verticalArrangement = Arrangement.spacedBy(4.dp)) {
                    Txt("${a?.volts?.let(::volts) ?: NA}   ${a?.amps?.let { amps(it, true) } ?: NA}", Fx.White, 20.sp)
                    Txt(b?.watts?.let(::watts) ?: NA, Fx.Cap, 16.sp)
                    val left = b?.minutesLeft
                    Txt(
                        when {
                            b == null || left == null -> ""
                            b.state == FireflyDgn.BANK_CHARGING -> "Full in ${hm(left)}"
                            b.state == FireflyDgn.BANK_DISCHARGING -> "Empty in ${hm(left)}"
                            else -> ""
                        },
                        if (b?.state == FireflyDgn.BANK_DISCHARGING) Fx.Warn else Fx.Power, 14.sp,
                    )
                }
            }
            for (p in 1..3) {
                val pk = c.pack(p, now)
                val d = c.packDetail(p, now)
                Row {
                    Txt("Pack $p", Fx.Cap, 14.sp, modifier = Modifier.width(64.dp))
                    Txt(
                        if (pk == null) "offline"
                        else "${pk.socPct.pct()}   ${volts(pk.volts)}   ${amps(pk.amps, true)}   ${d?.let { tempF(it.tempMaxC) } ?: NA}",
                        if (pk == null) Fx.Na else Fx.White, 14.sp,
                    )
                }
            }
        }
        Card(Modifier.fillMaxWidth()) {
            Cap("Shore power", Fx.Fresh)
            val lines = c.shoreLines(now)
            if (lines.isEmpty()) Txt(NA, Fx.Na, 20.sp)
            lines.forEach { l ->
                Txt("Line ${if (l.line == 0) "1" else "2"}:  ${volts(l.volts)}   ${amps(l.amps)}   ${watts(l.watts)}", Fx.White, 16.sp)
            }
            lines.firstOrNull()?.let { Txt(it.hz.orNa { "%.1f Hz".format(it) }, Fx.Cap, 14.sp) }
            c.pedestal(now)?.takeIf { it.errorCode != 0 }?.let {
                val code = if (it.errorCode >= 11) "F${it.errorCode - 10}" else "E${it.errorCode}"
                Txt("Power Watchdog error $code", Fx.Err, 15.sp, FontWeight.Medium)
            }
        }
        Card(Modifier.fillMaxWidth()) {
            Cap("Solar", Fx.Solar)
            val sa = c.solarA(now)
            val sb = c.solarB(now)
            Txt(sb?.pvWatts?.let(::watts) ?: NA, Fx.Solar, 24.sp, FontWeight.Medium)
            Txt("Panels ${sa?.pvVolts?.let(::volts) ?: NA}   ${sb?.pvAmps?.orNa { "%.1f A".format(it) } ?: NA}", Fx.White, 15.sp)
            Txt("Battery ${sa?.batteryVolts?.let { volts(it) } ?: NA}   controller ${sb?.controllerTempF?.orNa { "${it.toInt()}°F" } ?: NA}", Fx.Cap, 14.sp)
        }
    }
}

// ---------------------------------------------------------------- settings --

@Composable
fun SettingsScreen(m: UiModel, vm: CoachViewModel, onForget: () -> Unit, onBiometric: (Boolean) -> Unit, modifier: Modifier = Modifier) {
    val link = m.coach.link?.value
    val hb = m.coach.heartbeat(m.now)
    Column(modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(10.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
        Card(Modifier.fillMaxWidth()) {
            Cap("Coach")
            Txt(if (m.demo) "Demo (no coach)" else m.link.text, Fx.White, 16.sp)
            Txt("Hub: " + (link?.let { "v%d.%02d".format(it.major, it.minor) } ?: NA) + (m.hubInfo?.let { "  ($it)" } ?: ""), Fx.Cap, 14.sp)
            Txt("Gateway: " + (hb?.let { "v%d.%02d, up %s".format(it.fwMajor, it.fwMinor, hm(it.uptimeMin)) } ?: NA), Fx.Cap, 14.sp)
            Txt("Firefly G6 heard: " + yn(link?.g6), Fx.Cap, 14.sp)
            Txt("Gateway heard: " + yn(link?.gateway), Fx.Cap, 14.sp)
            Txt("Update network: " + (link?.let { if (it.updates) "on" else "off" } ?: NA), Fx.Cap, 14.sp)
        }
        Card(Modifier.fillMaxWidth()) {
            Cap("Bluetooth power")
            Txt("Strong carries further beyond the coach. Now: ${link?.let { "+${it.dbm} dBm" } ?: NA}", Fx.Cap, 14.sp)
            Row(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                listOf(PhoneLink.POWER_NORMAL to "NORMAL +9", PhoneLink.POWER_STRONG to "STRONG +20").forEach { (dbm, label) ->
                    val sel = link?.dbm == dbm
                    Btn(label, Modifier.weight(1f), bg = if (sel) Fx.Tanks else Fx.Btn, fg = if (sel) Fx.Ink else Fx.White) { vm.setPower(dbm) }
                }
            }
        }
        Card(Modifier.fillMaxWidth()) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                Column(Modifier.weight(1f)) {
                    Txt("Ask for fingerprint when opening", Fx.White, 16.sp)
                    Txt("Or face / screen lock. Off by default.", Fx.Cap, 13.sp)
                }
                Switch(m.askBiometric, onBiometric)
            }
        }
        Card(Modifier.fillMaxWidth()) {
            Cap("This phone")
            Txt("Forgetting deletes this phone's key for the coach and Android's pairing with it. To pair again, use ADD on the MAIN CABINET screen.", Fx.Cap, 13.sp)
            Btn(if (m.demo) "LEAVE DEMO" else "FORGET THIS COACH", Modifier.fillMaxWidth(), bg = Fx.Card2, fg = Fx.Err, border = Fx.Err, onClick = onForget)
        }
    }
}

private fun yn(b: Boolean?) = when (b) { null -> NA; true -> "yes"; false -> "NO" }

// -------------------------------------------------------------------- home --

/**
 * The main_cabinet idea: tanks, battery, shore, solar and the three zones at once.
 * [hide]: the section open beside it (two panes), so it is not shown twice.
 */
@Composable
fun HomeScreen(m: UiModel, vm: CoachViewModel, modifier: Modifier = Modifier, hide: Section? = null) {
    val now = m.now
    val c = m.coach
    Column(modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(10.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
        if (hide != Section.TANKS) {
            Card(Modifier.fillMaxWidth().clickableSection { vm.select(Section.TANKS) }) {
                Cap("Tanks", Fx.Tanks)
                TankBars(m, Modifier.fillMaxWidth(), barHeight = 70)
            }
        }
        if (hide != Section.POWER) {
            Row(Modifier.clickableSection { vm.select(Section.POWER) }, horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                val a = c.bankA(now)
                Card(Modifier.weight(1f)) {
                    BatteryRing(a?.socPct, a?.packsOnline, a?.packsConfigured, Modifier.align(Alignment.CenterHorizontally))
                }
                Column(Modifier.weight(1f), verticalArrangement = Arrangement.spacedBy(10.dp)) {
                    Card(Modifier.fillMaxWidth()) {
                        Cap("Bank")
                        Txt("${a?.volts?.let(::volts) ?: NA}  ${a?.amps?.let { amps(it, true) } ?: NA}", Fx.White, 16.sp)
                    }
                    Card(Modifier.fillMaxWidth()) {
                        Cap("Shore")
                        Txt(shoreSummary(c.shoreLines(now)), Fx.White, 16.sp)
                    }
                    Card(Modifier.fillMaxWidth()) {
                        Cap("Solar")
                        Txt(c.solarB(now)?.pvWatts?.let(::watts) ?: NA, Fx.Solar, 16.sp)
                    }
                }
            }
        }
        if (hide != Section.CLIMATE) {
            Card(Modifier.fillMaxWidth().clickableSection { vm.select(Section.CLIMATE) }) {
                Cap("Climate", Fx.Climate)
                m.zones.forEach { z ->
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        Txt(ZONE_NAMES.getOrElse(z.zone) { "ZONE" }, Fx.Cap, 14.sp, modifier = Modifier.weight(1f))
                        Txt(z.insideF?.let { "$it°" } ?: NA, Fx.White, 22.sp, modifier = Modifier.weight(1f))
                        Txt(
                            if (!z.valid) NA else CoachViewModel.modeName(z.mode) + (z.setpoint?.let { " $it°" } ?: ""),
                            if (z.pending) Fx.Pend else if (z.valid) modeColor(z.mode) else Fx.Na, 16.sp,
                        )
                    }
                }
            }
        }
    }
}

/** "119.0 V" over "L1 32 A · L2 30 A", L1 alone on a 30 A pedestal. */
fun shoreSummary(lines: List<FireflyDgn.ShoreLine>): String =
    if (lines.isEmpty()) NA
    else "${volts(lines[0].volts)}\n" + lines.joinToString(" · ") { "L${it.line + 1} ${amps(it.amps)}" }

private fun Modifier.clickableSection(onClick: () -> Unit) = this.then(
    Modifier.pointerInput(Unit) {
        awaitEachGesture {
            awaitFirstDown()
            if (waitForUpOrCancellation() != null) onClick()
        }
    },
)
