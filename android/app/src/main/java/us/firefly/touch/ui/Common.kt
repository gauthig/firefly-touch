package us.firefly.touch.ui

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.TextUnit
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import us.firefly.touch.UiModel
import us.firefly.touch.ble.LinkState
import us.firefly.touch.logic.ValveTap
import us.firefly.touch.protocol.FireflyDgn
import kotlin.math.roundToInt

const val NA = "--"

fun Double.orNa(fmt: (Double) -> String): String = if (isNaN()) NA else fmt(this)
fun Int?.pct(): String = this?.let { "$it%" } ?: NA

@Composable
fun Txt(text: String, color: Color = Fx.White, size: TextUnit = 16.sp, weight: FontWeight = FontWeight.Normal,
        modifier: Modifier = Modifier, align: TextAlign? = null) {
    Text(text, color = color, fontSize = size, fontWeight = weight, modifier = modifier, textAlign = align)
}

@Composable
fun Cap(text: String, color: Color = Fx.Cap) = Txt(text.uppercase(), color, 13.sp, FontWeight.Medium)

@Composable
fun Card(modifier: Modifier = Modifier, color: Color = Fx.Card, content: @Composable ColumnScope.() -> Unit) {
    Column(
        modifier.clip(RoundedCornerShape(14.dp)).background(color).padding(12.dp),
        verticalArrangement = Arrangement.spacedBy(6.dp),
        content = content,
    )
}

@Composable
fun Chip(text: String, bg: Color, fg: Color) {
    Txt(
        text, fg, 13.sp, FontWeight.Medium,
        Modifier.clip(RoundedCornerShape(50)).background(bg).padding(horizontal = 10.dp, vertical = 3.dp),
    )
}

@Composable
fun Btn(text: String, modifier: Modifier = Modifier, bg: Color = Fx.Btn, fg: Color = Fx.White,
        enabled: Boolean = true, border: Color? = null, onClick: () -> Unit) {
    Box(
        modifier
            .heightIn(min = 52.dp)
            .clip(RoundedCornerShape(12.dp))
            .background(if (enabled) bg else Fx.Card2)
            .let { if (border != null) it.border(2.dp, border, RoundedCornerShape(12.dp)) else it }
            .clickable(enabled = enabled, onClick = onClick)
            // Narrow: five mode buttons share a half-width pane on an unfolded phone.
            .padding(horizontal = 4.dp, vertical = 8.dp),
        contentAlignment = Alignment.Center,
    ) {
        Txt(text, if (enabled) fg else Fx.Na, 16.sp, FontWeight.Medium, align = TextAlign.Center)
    }
}

/** Header, top right, in the panels' order (#133): valve not closed, NO CONNECTION,
 *  tank >= 89 %, VALVE CTRL OFFLINE, then the fuller of grey and black. */
data class HeaderAlert(val text: String, val color: Color, val blink: Boolean)

fun headerAlert(m: UiModel): HeaderAlert {
    val now = m.now
    val c = m.coach
    val open = m.valves.firstOrNull { it.notClosed }
    if (open != null) return HeaderAlert("${valveName(open.valve)} VALVE OPEN", Fx.Err, true)
    if (m.link != LinkState.Ready || !c.g6Ok(now)) return HeaderAlert("NO CONNECTION", Fx.Err, false)
    val grey = c.tank(FireflyDgn.TANK_GREY, now)
    val black = c.tank(FireflyDgn.TANK_BLACK, now)
    val fuller = listOfNotNull(grey?.let { "Grey" to it }, black?.let { "Black" to it }).maxByOrNull { it.second }
    if (fuller != null && fuller.second >= 89) return HeaderAlert("${fuller.first} ${fuller.second}%", Fx.Err, true)
    if (m.valves.any { it.view == ValveTap.View.OFFLINE }) return HeaderAlert("VALVE CTRL OFFLINE", Fx.Warn, false)
    if (fuller == null) return HeaderAlert("Tanks $NA", Fx.Dim, false)
    return HeaderAlert("${fuller.first} ${fuller.second}%", if (fuller.second >= 80) Fx.Warn else Fx.White, false)
}

fun valveName(v: Int) = if (v == 0) "GREY" else "BLACK"

@Composable
fun Header(m: UiModel, title: String = "FIREFLY") {
    val a = headerAlert(m)
    val version = m.coach.link?.value?.let { "hub v%d.%02d".format(it.major, it.minor) }
    Row(
        Modifier.fillMaxWidth().background(Fx.Bar).padding(horizontal = 14.dp, vertical = 10.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Txt(title, Fx.White, 20.sp, FontWeight.Medium)
        if (version != null) {
            Spacer(Modifier.width(8.dp))
            Txt(version, Fx.Dim, 13.sp)
        }
        if (m.demo) {
            Spacer(Modifier.width(8.dp))
            Chip("DEMO", Fx.Pend, Fx.Ink)
        }
        Spacer(Modifier.weight(1f))
        val blinkOn = !a.blink || (m.now / 500) % 2 == 0L
        Box(Modifier.size(10.dp).clip(CircleShape).background(if (blinkOn) a.color.takeIf { it != Fx.White } ?: Fx.Power else Fx.Bar))
        Spacer(Modifier.width(8.dp))
        Txt(a.text, a.color, 16.sp, FontWeight.Medium)
    }
}

fun volts(v: Double) = v.orNa { "%.1f V".format(it) }
fun amps(a: Double, signed: Boolean = false) = a.orNa { if (signed) "%+.0f A".format(it) else "%.0f A".format(it) }
fun watts(w: Double) = w.orNa { "${it.roundToInt()} W" }
fun tempF(c: Double) = c.orNa { "${(it * 9 / 5 + 32).roundToInt()}°F" }
fun hm(min: Int) = "%dh %02dm".format(min / 60, min % 60)
