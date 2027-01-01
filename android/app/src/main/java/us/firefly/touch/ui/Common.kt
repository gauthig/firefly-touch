package us.firefly.touch.ui

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsPressedAsState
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
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.TextUnit
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import us.firefly.touch.UiModel
import us.firefly.touch.logic.CoachControl
import us.firefly.touch.logic.TankWarn
import kotlin.math.roundToInt

const val NA = "--"

fun Double.orNa(fmt: (Double) -> String): String = if (isNaN()) NA else fmt(this)
fun Int?.pct(): String = this?.let { "$it%" } ?: NA

/** About 15 % darker: how a control looks while a finger is on it. */
fun Color.pressed(): Color = Color(red * 0.85f, green * 0.85f, blue * 0.85f, alpha)

fun levelColor(l: CoachControl.Level): Color = when (l) {
    CoachControl.Level.ERR -> Fx.Err
    CoachControl.Level.WARN -> Fx.Warn
    CoachControl.Level.NORMAL -> Fx.White
    CoachControl.Level.DIM -> Fx.Dim
}

fun tankColor(l: TankWarn.Level): Color = when (l) {
    TankWarn.Level.FULL -> Fx.Err
    TankWarn.Level.WARN -> Fx.Warn
    TankWarn.Level.NORMAL -> Fx.White
}

@Composable
fun Txt(text: String, color: Color = Fx.White, size: TextUnit = 16.sp, weight: FontWeight = FontWeight.Normal,
        modifier: Modifier = Modifier, align: TextAlign? = null, oneLine: Boolean = false) {
    Text(
        text, color = color, fontSize = size, fontWeight = weight, modifier = modifier, textAlign = align,
        maxLines = if (oneLine) 1 else Int.MAX_VALUE, softWrap = !oneLine,
        overflow = if (oneLine) TextOverflow.Ellipsis else TextOverflow.Clip,
    )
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
fun Chip(text: String, bg: Color, fg: Color, border: Color? = null) {
    Txt(
        text, fg, 13.sp, FontWeight.Medium,
        Modifier.clip(RoundedCornerShape(50)).background(bg)
            .let { if (border != null) it.border(2.dp, border, RoundedCornerShape(50)) else it }
            .padding(horizontal = 10.dp, vertical = 3.dp),
    )
}

@Composable
fun Btn(text: String, modifier: Modifier = Modifier, bg: Color = Fx.Btn, fg: Color = Fx.White,
        enabled: Boolean = true, border: Color? = null, onClick: () -> Unit) {
    val src = remember { MutableInteractionSource() }
    val pressed by src.collectIsPressedAsState()
    val base = if (enabled) bg else Fx.Card2
    Box(
        modifier
            .heightIn(min = 52.dp)
            .clip(RoundedCornerShape(12.dp))
            .background(if (pressed) base.pressed() else base)
            .let { if (border != null) it.border(2.dp, border, RoundedCornerShape(12.dp)) else it }
            .clickable(interactionSource = src, indication = null, enabled = enabled, role = Role.Button, onClick = onClick)
            .padding(horizontal = 4.dp, vertical = 8.dp),
        contentAlignment = Alignment.Center,
    ) {
        Txt(text, if (enabled) fg else Fx.Na, 16.sp, FontWeight.Medium, align = TextAlign.Center)
    }
}

@Composable
fun Header(m: UiModel, title: String = "FIREFLY") {
    val a = m.alert
    val version = m.coach.link?.value?.let { "hub v%d.%02d".format(it.major, it.minor) }
    val color = levelColor(a.level)
    Row(
        Modifier.fillMaxWidth().background(Fx.Bar).padding(horizontal = 14.dp, vertical = 10.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Txt(title, Fx.White, 20.sp, FontWeight.Medium)
        if (version != null) {
            Spacer(Modifier.width(8.dp))
            Txt(version, Fx.Dim, 13.sp, oneLine = true)
        }
        Spacer(Modifier.weight(1f))
        val blinkOn = !a.blink || (m.now / 500) % 2 == 0L
        val dot = if (a.level == CoachControl.Level.NORMAL) Fx.Power else color
        Box(Modifier.size(10.dp).clip(CircleShape).background(if (blinkOn) dot else Fx.Bar))
        Spacer(Modifier.width(8.dp))
        Txt(a.text, color, 16.sp, FontWeight.Medium, oneLine = true)
    }
}

/** DEMO banner (owner's decision): the whole width, amber, with a way out. */
@Composable
fun DemoBanner(leave: () -> Unit) {
    Row(
        Modifier.fillMaxWidth().background(Fx.Pend).padding(start = 14.dp, end = 6.dp, top = 4.dp, bottom = 4.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Txt("DEMO – not connected to your coach", Fx.Ink, 15.sp, FontWeight.Medium, Modifier.weight(1f))
        Btn("LEAVE", Modifier.width(96.dp), bg = Fx.Ink, fg = Fx.Pend, onClick = leave)
    }
}

/** One line under the header saying why there is no connection. */
@Composable
fun ReasonStrip(text: String) {
    Txt(text, Fx.Warn, 14.sp, modifier = Modifier.fillMaxWidth().background(Fx.Card).padding(horizontal = 14.dp, vertical = 6.dp))
}

fun valveName(v: Int) = CoachControl.valveName(v)

fun volts(v: Double) = v.orNa { "%.1f V".format(it) }
fun amps(a: Double, signed: Boolean = false) = a.orNa { if (signed) "%+.0f A".format(it) else "%.0f A".format(it) }
fun watts(w: Double) = w.orNa { "${it.roundToInt()} W" }
fun tempF(c: Double) = c.orNa { "${(it * 9 / 5 + 32).roundToInt()}°F" }
fun hm(min: Int) = "%dh %02dm".format(min / 60, min % 60)
