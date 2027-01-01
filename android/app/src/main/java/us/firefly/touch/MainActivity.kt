package us.firefly.touch

import android.bluetooth.BluetoothAdapter
import android.content.Intent
import android.os.Bundle
import android.provider.Settings
import androidx.activity.SystemBarStyle
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.activity.result.contract.ActivityResultContracts
import androidx.activity.viewModels
import androidx.biometric.BiometricManager
import androidx.biometric.BiometricManager.Authenticators.BIOMETRIC_WEAK
import androidx.biometric.BiometricManager.Authenticators.DEVICE_CREDENTIAL
import androidx.biometric.BiometricPrompt
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.material3.windowsizeclass.ExperimentalMaterial3WindowSizeClassApi
import androidx.compose.material3.windowsizeclass.WindowWidthSizeClass
import androidx.compose.material3.windowsizeclass.calculateWindowSizeClass
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.core.content.ContextCompat
import androidx.fragment.app.FragmentActivity
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.lifecycleScope
import androidx.lifecycle.repeatOnLifecycle
import androidx.window.layout.FoldingFeature
import androidx.window.layout.WindowInfoTracker
import kotlinx.coroutines.launch
import us.firefly.touch.ble.BleHub
import us.firefly.touch.ui.AppRoot
import us.firefly.touch.ui.FireflyTheme
import us.firefly.touch.ui.Fx
import us.firefly.touch.ui.Layout
import us.firefly.touch.ui.RootActions

/**
 * One activity. The ViewModel keeps the coach model, the section on screen and the
 * Bluetooth link, so folding or unfolding (a configuration change) changes only the
 * layout. Extras for screenshots and testing: `--ez demo true`, `--es section CLIMATE`,
 * `--es scenario valve|full|lost|connecting` (demo only).
 */
class MainActivity : FragmentActivity() {
    private val vm: CoachViewModel by viewModels()
    private var tabletop by mutableStateOf(false)

    private val permissions = registerForActivityResult(ActivityResultContracts.RequestMultiplePermissions()) {
        vm.retry()
    }
    private val enableBt = registerForActivityResult(ActivityResultContracts.StartActivityForResult()) {
        vm.retry()
    }

    @OptIn(ExperimentalMaterial3WindowSizeClassApi::class)
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        // Dark bars with light icons, whatever the phone's own theme.
        enableEdgeToEdge(SystemBarStyle.dark(0xFF111729.toInt()), SystemBarStyle.dark(0xFF111729.toInt()))
        vm.ensureStarted(intent.getBooleanExtra("demo", false), intent.getStringExtra("scenario"))   // no-op after a fold or rotation
        if (savedInstanceState == null) {
            intent.getStringExtra("section")?.let { s -> Section.entries.firstOrNull { it.name == s }?.let(vm::select) }
        }

        // Half-folded flat (tabletop): split at the horizontal hinge.
        lifecycleScope.launch {
            repeatOnLifecycle(Lifecycle.State.STARTED) {
                WindowInfoTracker.getOrCreate(this@MainActivity).windowLayoutInfo(this@MainActivity).collect { info ->
                    val f = info.displayFeatures.filterIsInstance<FoldingFeature>().firstOrNull()
                    tabletop = f != null && f.state == FoldingFeature.State.HALF_OPENED &&
                        f.orientation == FoldingFeature.Orientation.HORIZONTAL
                }
            }
        }

        setContent {
            FireflyTheme {
                val m by vm.ui.collectAsState()
                val locked by vm.locked.collectAsState()
                val width = calculateWindowSizeClass(this).widthSizeClass
                val layout = when {
                    tabletop -> Layout.TABLETOP
                    width == WindowWidthSizeClass.Compact -> Layout.COMPACT
                    else -> Layout.TWO_PANE
                }
                Box(Modifier.fillMaxSize().background(Fx.Bar).safeDrawingPadding()) {
                    AppRoot(
                        m, vm, layout, locked,
                        RootActions(
                            askPermission = { permissions.launch(BleHub.requiredPermissions().toTypedArray()) },
                            enableBluetooth = ::enableBluetooth,
                            setBiometric = ::setBiometric,
                            unlock = ::authenticate,
                            openBluetoothSettings = { startActivity(Intent(Settings.ACTION_BLUETOOTH_SETTINGS)) },
                        ),
                    )
                }
            }
        }
    }

    override fun onStart() {
        super.onStart()
        vm.foreground()
    }

    override fun onStop() {
        super.onStop()
        // Folding is a configuration change: it must not lock the app or drop the link.
        // Otherwise: STOP any ramp, lock, and let the link go after a 60 s grace.
        if (!isChangingConfigurations) vm.background()
    }

    private fun enableBluetooth() {
        val granted = BleHub.requiredPermissions().all {
            ContextCompat.checkSelfPermission(this, it) == android.content.pm.PackageManager.PERMISSION_GRANTED
        }
        if (!granted) {
            permissions.launch(BleHub.requiredPermissions().toTypedArray())
            return
        }
        enableBt.launch(Intent(BluetoothAdapter.ACTION_REQUEST_ENABLE))
    }

    private val authenticators = BIOMETRIC_WEAK or DEVICE_CREDENTIAL

    private fun setBiometric(on: Boolean) {
        if (on && BiometricManager.from(this).canAuthenticate(authenticators) != BiometricManager.BIOMETRIC_SUCCESS) {
            vm.notice("Set up a fingerprint, face or screen lock on this phone first")
            return
        }
        vm.setBiometric(on)
    }

    private fun authenticate() {
        val prompt = BiometricPrompt(
            this, ContextCompat.getMainExecutor(this),
            object : BiometricPrompt.AuthenticationCallback() {
                override fun onAuthenticationSucceeded(result: BiometricPrompt.AuthenticationResult) = vm.unlock()
            },
        )
        prompt.authenticate(
            BiometricPrompt.PromptInfo.Builder()
                .setTitle("Firefly")
                .setSubtitle("Unlock the coach controls")
                .setAllowedAuthenticators(authenticators)
                .build(),
        )
    }
}
