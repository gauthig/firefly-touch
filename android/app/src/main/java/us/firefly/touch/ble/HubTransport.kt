package us.firefly.touch.ble

import kotlinx.coroutines.flow.StateFlow

/** Where the app stands with the hub. [text] is what the header / pairing screen says. */
sealed class LinkState(val text: String) {
    data object Idle : LinkState("Starting")
    data object NeedPermission : LinkState("Allow Nearby devices (Bluetooth) to reach the coach")
    data object BluetoothOff : LinkState("Bluetooth is off")
    data object NotPaired : LinkState("This phone is not paired with the coach yet")
    data object Scanning : LinkState("Looking for firefly-hub...")
    data object Bonding : LinkState("Type the code main_cabinet shows")
    data class Connecting(val attempt: Int) : LinkState("Connecting to the coach")
    data object SigningIn : LinkState("Signing in")
    data object Ready : LinkState("Connected")
    data class Waiting(val seconds: Int) : LinkState("NO CONNECTION - trying again in ${seconds}s")
    data class PairAgain(val why: String) : LinkState(why)
    data class Failed(val why: String) : LinkState(why)
}

/**
 * The hub as the rest of the app sees it: the real Bluetooth link or the demo coach.
 * Status messages go to the listener given at construction, as raw bytes.
 */
interface HubTransport {
    val state: StateFlow<LinkState>
    val hubInfo: StateFlow<String?>

    fun start()
    fun stop()

    /** Start pairing (scan, then Android's bonding dialog). */
    fun pair()

    /** Write one command. False if not signed in (nothing is queued for later). */
    fun send(command: ByteArray): Boolean

    /** Delete the app secret and remove the bond. */
    fun forget()
}

/** Callbacks from a transport to the coach model. */
interface HubListener {
    /** Signed in: clear old readings; the status stream follows. */
    fun onSignedIn()
    fun onStatus(message: ByteArray)
    fun onLinkDown()
}
