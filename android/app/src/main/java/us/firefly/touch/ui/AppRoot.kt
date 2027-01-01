package us.firefly.touch.ui

import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlinx.coroutines.delay
import us.firefly.touch.CoachViewModel
import us.firefly.touch.Section
import us.firefly.touch.UiModel
import us.firefly.touch.ble.LinkState
import us.firefly.touch.protocol.FireflyDgn

/** How the window is arranged. Chosen by width (WindowSizeClass), not by device. */
enum class Layout { COMPACT, TWO_PANE, TABLETOP }

class RootActions(
    val askPermission: () -> Unit,
    val enableBluetooth: () -> Unit,
    val setBiometric: (Boolean) -> Unit,
    val unlock: () -> Unit,
)

@Composable
fun AppRoot(m: UiModel, vm: CoachViewModel, layout: Layout, locked: Boolean, actions: RootActions) {
    Box(Modifier.fillMaxSize().background(Fx.Bg)) {
        when {
            locked -> LockScreen(actions.unlock)
            !m.demo && m.link.needsSetup() -> PairingScreen(m, vm, actions)
            else -> Controls(m, vm, layout, actions)
        }
        m.notice?.let { Notice(it) { vm.dismissNotice() } }
    }
}

/** States where the owner has to do something before there is anything to show. */
private fun LinkState.needsSetup() = this is LinkState.NotPaired || this is LinkState.Scanning ||
    this is LinkState.Bonding || this is LinkState.PairAgain || this is LinkState.Failed ||
    this is LinkState.NeedPermission || this is LinkState.BluetoothOff

@Composable
private fun Controls(m: UiModel, vm: CoachViewModel, layout: Layout, actions: RootActions) {
    var confirmForget by remember { mutableStateOf(false) }
    val section: @Composable (Section, Modifier) -> Unit = { s, mod ->
        when (s) {
            Section.HOME -> HomeScreen(m, vm, mod)
            Section.LIGHTS -> LightsScreen(m, vm, mod)
            Section.TANKS -> TanksScreen(m, vm, mod)
            Section.CLIMATE -> ClimateScreen(m, vm, mod)
            Section.POWER -> PowerScreen(m, mod)
            Section.SETTINGS -> SettingsScreen(m, vm, { confirmForget = true }, actions.setBiometric, mod)
        }
    }
    Column(Modifier.fillMaxSize()) {
        Header(m)
        when (layout) {
            Layout.COMPACT -> {
                section(m.section, Modifier.weight(1f))
                TabBar(m, vm, listOf(Section.LIGHTS, Section.TANKS, Section.CLIMATE, Section.POWER, Section.SETTINGS))
            }
            Layout.TWO_PANE -> {
                // main_cabinet's idea: home on one side, the chosen section beside it.
                // On the Fold the split lands on the hinge, which is at the centre.
                Row(Modifier.weight(1f)) {
                    HomeScreen(m, vm, Modifier.weight(1f))
                    section(if (m.section == Section.HOME) Section.LIGHTS else m.section, Modifier.weight(1f))
                }
                TabBar(m, vm, listOf(Section.LIGHTS, Section.TANKS, Section.CLIMATE, Section.POWER, Section.SETTINGS))
            }
            Layout.TABLETOP -> {
                // Half-folded flat: readings above the hinge, controls below it.
                HomeScreen(m, vm, Modifier.weight(1f))
                section(if (m.section == Section.HOME) Section.LIGHTS else m.section, Modifier.weight(1f))
                TabBar(m, vm, listOf(Section.LIGHTS, Section.TANKS, Section.CLIMATE, Section.POWER, Section.SETTINGS))
            }
        }
    }
    if (confirmForget) {
        AlertDialog(
            onDismissRequest = { confirmForget = false },
            title = { Text(if (m.demo) "Leave the demo?" else "Forget this coach?") },
            text = {
                Text(
                    if (m.demo) "The app goes back to pairing." else
                        "This phone's app secret and its Bluetooth pairing with firefly-hub are deleted. " +
                        "To use the app again, pair again with ADD PHONE on main_cabinet.",
                )
            },
            confirmButton = { TextButton({ confirmForget = false; if (m.demo) vm.begin(false) else vm.forget() }) { Text(if (m.demo) "LEAVE" else "FORGET") } },
            dismissButton = { TextButton({ confirmForget = false }) { Text("CANCEL") } },
        )
    }
}

@Composable
private fun TabBar(m: UiModel, vm: CoachViewModel, tabs: List<Section>) {
    val now = m.now
    Row(
        Modifier.fillMaxWidth().background(Fx.Bar).padding(6.dp),
        horizontalArrangement = Arrangement.spacedBy(6.dp),
    ) {
        tabs.forEach { s ->
            val color = when (s) {
                Section.LIGHTS -> Fx.Lights
                Section.TANKS -> Fx.Tanks
                Section.CLIMATE -> Fx.Climate
                Section.POWER -> Fx.Power
                else -> Fx.Cap
            }
            val value = when (s) {
                Section.LIGHTS -> m.coach.insideOn(now)?.let { "$it on" } ?: NA
                Section.TANKS -> m.coach.tank(FireflyDgn.TANK_GREY, now)?.let { "Grey $it%" } ?: NA
                Section.CLIMATE -> m.zones.firstOrNull { it.valid }?.insideF?.let { "$it°" } ?: NA
                Section.POWER -> m.coach.bankA(now)?.socPct.pct()
                else -> "•••"
            }
            val sel = m.section == s
            Column(
                Modifier.weight(if (s == Section.SETTINGS) 0.7f else 1f)
                    .heightIn(min = 60.dp)
                    .clip(RoundedCornerShape(12.dp))
                    .background(if (sel) Fx.Card2 else Fx.Card)
                    .clickable { vm.select(s) }
                    .padding(vertical = 6.dp),
                horizontalAlignment = Alignment.CenterHorizontally,
            ) {
                Box(Modifier.width(40.dp).height(3.dp).background(if (sel) color else Color.Transparent))
                TabTxt(value, Fx.White, 16.sp, maxOneLine = true)
                TabTxt(if (s == Section.SETTINGS) "MORE" else s.title, color, 11.sp, FontWeight.Medium)
            }
        }
    }
}

@Composable
private fun TabTxt(text: String, color: Color, size: androidx.compose.ui.unit.TextUnit, weight: FontWeight = FontWeight.Normal, maxOneLine: Boolean = false) {
    Text(text, color = color, fontSize = size, fontWeight = weight, maxLines = if (maxOneLine) 1 else Int.MAX_VALUE)
}

@Composable
private fun PairingScreen(m: UiModel, vm: CoachViewModel, actions: RootActions) {
    Column(
        Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(24.dp),
        verticalArrangement = Arrangement.spacedBy(14.dp),
    ) {
        Txt("FIREFLY", Fx.White, 28.sp, FontWeight.Medium)
        Txt("Pair this phone with your coach", Fx.Cap, 18.sp)
        Card(Modifier.fillMaxWidth()) {
            Step("1", "On main_cabinet, hold the UPDATES chip, then tap ADD PHONE. A code appears there.")
            Step("2", "Tap PAIR below. Android asks to pair with firefly-hub: type the 6-digit code main_cabinet shows.")
            Step("3", "Wait here. The app sets itself up with the coach; this has to happen within 10 minutes of pairing.")
        }
        val state = m.link
        Txt(state.text, if (state is LinkState.Failed || state is LinkState.PairAgain) Fx.Warn else Fx.White, 16.sp)
        when (state) {
            LinkState.NeedPermission -> Btn("ALLOW BLUETOOTH", Modifier.fillMaxWidth(), Fx.Tanks, Fx.Ink) { actions.askPermission() }
            LinkState.BluetoothOff -> Btn("TURN BLUETOOTH ON", Modifier.fillMaxWidth(), Fx.Tanks, Fx.Ink) { actions.enableBluetooth() }
            is LinkState.PairAgain -> Btn("FORGET AND PAIR AGAIN", Modifier.fillMaxWidth(), Fx.Tanks, Fx.Ink) { vm.forget(); vm.pair() }
            LinkState.Scanning, LinkState.Bonding -> Btn("WAITING...", Modifier.fillMaxWidth(), enabled = false) {}
            else -> Btn("PAIR", Modifier.fillMaxWidth(), Fx.Tanks, Fx.Ink) { vm.pair() }
        }
        Btn("TRY THE DEMO (no coach)", Modifier.fillMaxWidth()) { vm.begin(true) }
    }
}

@Composable
private fun Step(n: String, text: String) {
    Row(horizontalArrangement = Arrangement.spacedBy(12.dp)) {
        Txt(n, Fx.Tanks, 20.sp, FontWeight.Medium)
        Txt(text, Fx.White, 16.sp)
    }
}

@Composable
private fun LockScreen(unlock: () -> Unit) {
    LaunchedEffect(Unit) { unlock() }
    Column(Modifier.fillMaxSize().padding(24.dp), verticalArrangement = Arrangement.Center, horizontalAlignment = Alignment.CenterHorizontally) {
        Txt("FIREFLY", Fx.White, 28.sp, FontWeight.Medium)
        Txt("Locked", Fx.Cap, 18.sp)
        Btn("UNLOCK", Modifier.fillMaxWidth().padding(top = 24.dp), Fx.Tanks, Fx.Ink) { unlock() }
    }
}

@Composable
private fun Notice(text: String, dismiss: () -> Unit) {
    LaunchedEffect(text) {
        delay(5000)
        dismiss()
    }
    Box(Modifier.fillMaxSize().padding(16.dp), contentAlignment = Alignment.BottomCenter) {
        Text(
            text, color = Fx.Ink, fontSize = 15.sp, textAlign = TextAlign.Center,
            modifier = Modifier.fillMaxWidth().padding(bottom = 72.dp).clip(RoundedCornerShape(12.dp))
                .background(Fx.Pend).clickable(onClick = dismiss).padding(14.dp),
        )
    }
}
