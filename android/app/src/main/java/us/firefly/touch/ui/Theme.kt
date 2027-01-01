package us.firefly.touch.ui

import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.darkColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.ui.graphics.Color

/** The panels' colours (main/ui/ui_kit.h), so the app looks like the wall panels. */
object Fx {
    val Lights = Color(0xFFF59E0B)
    val Outside = Color(0xFF6366F1)
    val Climate = Color(0xFFA855F7)
    val Power = Color(0xFF22C55E)
    val Solar = Color(0xFFFACC15)
    val Tanks = Color(0xFF06B6D4)
    val Fresh = Color(0xFF38BDF8)
    val Grey = Color(0xFF94A3B8)
    val Black = Color(0xFFA0673F)
    val Warn = Color(0xFFF97316)
    val Err = Color(0xFFEF4444)
    val Heat = Color(0xFFFB7185)
    val Pend = Color(0xFFFFB020)
    val Card = Color(0xFF18213D)
    val Card2 = Color(0xFF1F2A4D)
    val Btn = Color(0xFF26305A)
    val BtnBorder = Color(0xFF55608F)
    val Dim = Color(0xFF8B95B8)
    val Cap = Color(0xFFA8B1D0)
    val Na = Color(0xFF64748B)
    val Track = Color(0xFF25304F)
    val Well = Color(0xFF0E1530)
    val Bg = Color(0xFF0B0F1E)
    val Bar = Color(0xFF111729)
    val White = Color(0xFFFFFFFF)
    val Ink = Color(0xFF0B0B14)
    val LitBg = Color(0xFFFFD27A)
    val LitText = Color(0xFF2A1A00)
    val LitBar = Color(0xFFB86E00)
    val OkBg = Color(0xFF14532D)
    val OkText = Color(0xFF86EFAC)
    val Aqua = Color(0xFFF97316)
}

@Composable
fun FireflyTheme(content: @Composable () -> Unit) {
    MaterialTheme(
        colorScheme = darkColorScheme(
            background = Fx.Bg, surface = Fx.Card, primary = Fx.Tanks, onPrimary = Fx.Ink,
            onBackground = Fx.White, onSurface = Fx.White,
        ),
        content = content,
    )
}
