package us.firefly.touch.ble

import kotlinx.coroutines.flow.StateFlow

/**
 * Where the app stands with the hub. [text] is what the pairing / settings screen says.
 * Wording names the MAIN CABINET screen as the owner sees it, never the firmware name.
 */
sealed class LinkState(val text: String) {
    data object Idle : LinkState("Starting")
    data object NeedPermission : LinkState("Allow Nearby devices (Bluetooth) to reach the coach")
    data object BluetoothOff : LinkState("Bluetooth is off")
    data object NotPaired : LinkState("This phone is not paired with the coach yet")
    data object Scanning : LinkState("Looking for the coach (firefly-hub)…")
    data object Bonding : LinkState("When Android asks, type the 6-digit code the MAIN CABINET screen shows")

    /** [afterLoss]: reconnecting after a lost link, not a first or resumed start. */
    data class Connecting(val attempt: Int, val afterLoss: Boolean = false) : LinkState("Connecting to the coach")
    data class SigningIn(val afterLoss: Boolean = false) : LinkState("Signing in")
    data object Ready : LinkState("Connected")
    data class Waiting(val seconds: Int) : LinkState("NO CONNECTION - trying again in ${seconds}s")
    data object Removing : LinkState("Removing the coach from this phone…")
    data object Removed : LinkState("The coach was removed from this phone. To use it again, pair it again.")
    data object StillBonded : LinkState("Android kept the pairing. Tap firefly-hub › Unpair, then come back.")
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

    /** Connect if not already connected or connecting. Safe to call any number of times. */
    fun start()
    fun stop()

    /** Start pairing (scan, then Android's bonding dialog). */
    fun pair()

    /** Stop a pairing in progress (the CANCEL button). */
    fun cancelPairing()

    /** Queue one command. False if not signed in (nothing is queued for later). */
    fun send(command: ByteArray): Boolean

    /** Ask the hub for its catalog and snapshot again (pull to refresh). */
    fun resync()

    /** Delete the app secret and remove the bond; then pair again if [thenPair]. */
    fun forget(thenPair: Boolean = false)
}

/** Callbacks from a transport to the coach model. */
interface HubListener {
    /** Signed in: clear old readings; the status stream follows. */
    fun onSignedIn()
    fun onStatus(message: ByteArray)
    fun onLinkDown()

    /** A queued command could not be written. */
    fun onCommandFailed(command: ByteArray) {}
}
