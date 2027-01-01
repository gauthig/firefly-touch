package us.firefly.touch.ui

import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsPressedAsState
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
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlinx.coroutines.delay
import us.firefly.touch.CoachViewModel
import us.firefly.touch.Section
import us.firefly.touch.UiModel
import us.firefly.touch.ble.LinkState
import us.firefly.touch.logic.TankWarn

/** How the window is arranged. Chosen by width (WindowSizeClass), not by device. */
enum class Layout { COMPACT, TWO_PANE, TABLETOP }

class RootActions(
    val askPermission: () -> Unit,
    val enableBluetooth: () -> Unit,
    val setBiometric: (Boolean) -> Unit,
    val unlock: () -> Unit,
    val openBluetoothSettings: () -> Unit,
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
    this is LinkState.NeedPermission || this is LinkState.BluetoothOff || this is LinkState.Removing ||
    this is LinkState.Removed || this is LinkState.StillBonded

@Composable
private fun Controls(m: UiModel, vm: CoachViewModel, layout: Layout, actions: RootActions) {
    var confirmForget by remember { mutableStateOf(false) }
    val section: @Composable (Section, Modifier) -> Unit = { s, mod ->
        when (s) {
            Section.HOME -> HomeScreen(m, vm, mod)
            Section.LIGHTS -> LightsScreen(m, vm, mod)
            Section.TANKS -> TanksScreen(m, mod)
            Section.CLIMATE -> ClimateScreen(m, vm, mod)
            Section.POWER -> PowerScreen(m, mod)
            Section.SETTINGS -> SettingsScreen(m, vm, { confirmForget = true }, actions.setBiometric, mod)
        }
    }
    val wideTabs = listOf(Section.LIGHTS, Section.TANKS, Section.CLIMATE, Section.POWER, Section.SETTINGS)
    Column(Modifier.fillMaxSize()) {
        Header(m)
        if (m.demo) DemoBanner { vm.begin(false) }
        m.reason?.let { ReasonStrip(it) }
        when (layout) {
            Layout.COMPACT -> {
                section(m.section, Modifier.weight(1f))
                TabBar(m, vm, listOf(Section.HOME) + wideTabs)
            }
            Layout.TWO_PANE -> {
                // main_cabinet's idea: home on one side, the chosen section beside it.
                // On the Fold the split lands on the hinge, which is at the centre.
                val right = if (m.section == Section.HOME) Section.LIGHTS else m.section
                Row(Modifier.weight(1f)) {
                    HomeScreen(m, vm, Modifier.weight(1f), hide = right)
                    section(right, Modifier.weight(1f))
                }
                TabBar(m, vm, wideTabs)
            }
            Layout.TABLETOP -> {
                // Half-folded flat: readings above the hinge, controls below it.
                val right = if (m.section == Section.HOME) Section.LIGHTS else m.section
                HomeScreen(m, vm, Modifier.weight(1f), hide = right)
                section(right, Modifier.weight(1f))
                TabBar(m, vm, wideTabs)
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
                        "This phone's key for the coach and its Bluetooth pairing are deleted. " +
                        "To use the app again, pair again with ADD on the MAIN CABINET screen.",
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
            var valueColor = Fx.White
            val value = when (s) {
                Section.HOME -> "⌂"
                Section.LIGHTS -> m.coach.insideOn(now)?.let { "$it on" } ?: NA
                Section.TANKS -> {
                    val t = TankWarn.tab(m.coach, m.valves.getOrNull(0)?.notClosed == true, m.valves.getOrNull(1)?.notClosed == true, now)
                    t?.let { valueColor = tankColor(it.second) }
                    t?.first ?: NA
                }
                Section.CLIMATE -> m.zones.firstOrNull { it.valid }?.insideF?.let { "$it°" } ?: NA
                Section.POWER -> m.coach.bankA(now)?.socPct.pct()
                Section.SETTINGS -> if (m.demo) "Demo" else "•••"
            }
            val sel = m.section == s
            val src = remember { MutableInteractionSource() }
            val pressed by src.collectIsPressedAsState()
            val bg = if (sel) Fx.Card2 else Fx.Card
            Column(
                Modifier.weight(if (s == Section.SETTINGS || s == Section.HOME) 0.8f else 1f)
                    .heightIn(min = 60.dp)
                    .clip(RoundedCornerShape(12.dp))
                    .background(if (pressed) bg.pressed() else bg)
                    .clickable(interactionSource = src, indication = null, role = Role.Tab) { vm.select(s) }
                    .padding(vertical = 6.dp, horizontal = 2.dp),
                horizontalAlignment = Alignment.CenterHorizontally,
            ) {
                Box(Modifier.width(40.dp).height(3.dp).background(if (sel) color else Color.Transparent))
                // Shrinks for long values ("Both OPEN"), then ellipsizes: never wraps.
                val size = when { value.length <= 5 -> 16.sp; value.length <= 8 -> 14.sp; else -> 12.sp }
                Txt(value, valueColor, size, oneLine = true)
                Txt(s.title, color, 11.sp, FontWeight.Medium, oneLine = true)
            }
        }
    }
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
            Step("1", "On the MAIN CABINET screen, hold UPDATES OFF (top middle) for 2 seconds. Tap ADD. A 6-digit code appears. You have 2 minutes.")
            Step("2", "Tap PAIR below. When Android asks, type that code.")
            Step("3", "Wait here until the app opens.")
        }
        val state = m.link
        val bad = state is LinkState.Failed || state is LinkState.PairAgain || state is LinkState.StillBonded
        Txt(state.text, if (bad) Fx.Warn else Fx.White, 16.sp)
        when (state) {
            LinkState.NeedPermission -> Btn("ALLOW BLUETOOTH", Modifier.fillMaxWidth(), Fx.Tanks, Fx.Ink) { actions.askPermission() }
            LinkState.BluetoothOff -> Btn("TURN BLUETOOTH ON", Modifier.fillMaxWidth(), Fx.Tanks, Fx.Ink) { actions.enableBluetooth() }
            is LinkState.PairAgain -> Btn("PAIR AGAIN", Modifier.fillMaxWidth(), Fx.Tanks, Fx.Ink) { vm.pairAgain() }
            LinkState.Scanning, LinkState.Bonding -> {
                Btn("WAITING...", Modifier.fillMaxWidth(), enabled = false) {}
                Btn("CANCEL", Modifier.fillMaxWidth()) { vm.cancelPairing() }
            }
            LinkState.Removing -> Btn("WAITING...", Modifier.fillMaxWidth(), enabled = false) {}
            LinkState.StillBonded -> {
                Btn("OPEN BLUETOOTH SETTINGS", Modifier.fillMaxWidth(), Fx.Tanks, Fx.Ink) { actions.openBluetoothSettings() }
                Btn("CHECK AGAIN", Modifier.fillMaxWidth()) { vm.retry() }
            }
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
