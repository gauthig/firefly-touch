package us.firefly.touch.ble

import android.Manifest
import android.annotation.SuppressLint
import android.bluetooth.BluetoothAdapter
import android.bluetooth.BluetoothDevice
import android.bluetooth.BluetoothGatt
import android.bluetooth.BluetoothGattCallback
import android.bluetooth.BluetoothGattCharacteristic
import android.bluetooth.BluetoothGattDescriptor
import android.bluetooth.BluetoothManager
import android.bluetooth.BluetoothProfile
import android.bluetooth.le.ScanCallback
import android.bluetooth.le.ScanFilter
import android.bluetooth.le.ScanResult
import android.bluetooth.le.ScanSettings
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.content.pm.PackageManager
import android.os.Build
import android.util.Log
import androidx.core.content.ContextCompat
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withTimeoutOrNull
import us.firefly.touch.protocol.PhoneLink
import java.security.SecureRandom
import java.util.TimeZone

/**
 * The Bluetooth LE link to the services hub. Mirrors tools/phone_test.py, the client
 * proven on the real hub:
 *
 *   connect -> MTU 247 -> discover -> read info -> indicate on session -> HELLO
 *   NEED_SECRET -> SET_SECRET (random 32 bytes, kept in the Keystore) -> CHALLENGE
 *   CHALLENGE   -> ANSWER = HMAC-SHA256(secret, label || challenge)
 *   OK          -> notify on status -> SYNC -> TIME; the hub then sends the catalog,
 *                  a snapshot and every change.
 *
 * Android's GATT runs one operation at a time, so every operation here goes through
 * [op], which holds a mutex and waits for the matching callback (10 s timeout). A lost
 * link, a timeout or GATT error 133 closes the GATT object and reconnects with backoff
 * (1, 2, 5, 10, 30 s); pairing problems stop the retries and ask the owner instead.
 */
@SuppressLint("MissingPermission")   // every entry point checks hasPermissions() first
class BleHub(
    private val context: Context,
    private val scope: CoroutineScope,
    private val secrets: SecretStore,
    private val listener: HubListener,
) : HubTransport {

    private val _state = MutableStateFlow<LinkState>(LinkState.Idle)
    override val state: StateFlow<LinkState> = _state
    private val _info = MutableStateFlow<String?>(null)
    override val hubInfo: StateFlow<String?> = _info

    private val adapter: BluetoothAdapter? =
        (context.getSystemService(Context.BLUETOOTH_SERVICE) as? BluetoothManager)?.adapter

    private var gatt: BluetoothGatt? = null
    private var runJob: Job? = null
    private var retryJob: Job? = null
    private var attempt = 0
    private var wanted = false
    private var signedIn = false

    private val opLock = Mutex()
    @Volatile private var pending: CompletableDeferred<Any?>? = null
    @Volatile private var pendingKind: String = ""
    private val session = Channel<ByteArray>(Channel.UNLIMITED)

    // ------------------------------------------------------------ public --

    override fun start() {
        wanted = true
        connectBonded()
    }

    override fun stop() {
        wanted = false
        retryJob?.cancel()
        closeGatt()
        _state.value = LinkState.Idle
    }

    override fun pair() {
        if (!ready()) return
        wanted = true
        retryJob?.cancel()
        closeGatt()
        bondedHub()?.let { connect(it); return }
        scanThenBond()
    }

    override fun send(command: ByteArray): Boolean {
        val g = gatt ?: return false
        if (!signedIn) return false
        scope.launch { write(g, PhoneLink.COMMAND, command) }
        return true
    }

    override fun forget() {
        wanted = false
        retryJob?.cancel()
        val dev = bondedHub()
        closeGatt()
        secrets.clear()
        if (dev != null) {
            // removeBond() is not public API; it has worked since API 19 and is what
            // the Settings app calls. If it fails, the owner removes it in Settings.
            runCatching { dev.javaClass.getMethod("removeBond").invoke(dev) }
        }
        _state.value = LinkState.NotPaired
    }

    // ---------------------------------------------------------- checking --

    fun hasPermissions(): Boolean = requiredPermissions().all {
        ContextCompat.checkSelfPermission(context, it) == PackageManager.PERMISSION_GRANTED
    }

    private fun ready(): Boolean {
        if (!hasPermissions()) {
            _state.value = LinkState.NeedPermission
            return false
        }
        if (adapter == null || !adapter.isEnabled) {
            _state.value = LinkState.BluetoothOff
            return false
        }
        return true
    }

    private fun bondedHub(): BluetoothDevice? =
        adapter?.bondedDevices?.firstOrNull { it.name == PhoneLink.HUB_NAME }

    private fun connectBonded() {
        if (!ready()) return
        val dev = bondedHub()
        if (dev == null) {
            _state.value = LinkState.NotPaired
            return
        }
        connect(dev)
    }

    // ------------------------------------------------------------ pairing --

    private var scanCb: ScanCallback? = null

    private fun scanThenBond() {
        val scanner = adapter?.bluetoothLeScanner ?: run { _state.value = LinkState.BluetoothOff; return }
        _state.value = LinkState.Scanning
        val cb = object : ScanCallback() {
            override fun onScanResult(callbackType: Int, result: ScanResult) {
                stopScan()
                bond(result.device)
            }

            override fun onScanFailed(errorCode: Int) {
                scanCb = null
                _state.value = LinkState.Failed("Bluetooth scan failed ($errorCode)")
            }
        }
        scanCb = cb
        scanner.startScan(
            listOf(ScanFilter.Builder().setDeviceName(PhoneLink.HUB_NAME).build()),
            ScanSettings.Builder().setScanMode(ScanSettings.SCAN_MODE_LOW_LATENCY).build(),
            cb,
        )
        scope.launch {
            delay(SCAN_MS)
            if (scanCb === cb) {
                stopScan()
                _state.value = LinkState.Failed("firefly-hub not found: is ADD PHONE on, and the coach within range?")
            }
        }
    }

    private fun stopScan() {
        scanCb?.let { runCatching { adapter?.bluetoothLeScanner?.stopScan(it) } }
        scanCb = null
    }

    private fun bond(dev: BluetoothDevice) {
        if (dev.bondState == BluetoothDevice.BOND_BONDED) {
            connect(dev)
            return
        }
        _state.value = LinkState.Bonding
        val receiver = object : BroadcastReceiver() {
            override fun onReceive(c: Context, i: Intent) {
                val d = deviceExtra(i) ?: return
                if (d.address != dev.address) return
                when (i.getIntExtra(BluetoothDevice.EXTRA_BOND_STATE, BluetoothDevice.ERROR)) {
                    BluetoothDevice.BOND_BONDED -> {
                        runCatching { context.unregisterReceiver(this) }
                        // A new bond: any secret from an older pairing is worthless.
                        secrets.clear()
                        connect(d)
                    }
                    BluetoothDevice.BOND_NONE -> {
                        runCatching { context.unregisterReceiver(this) }
                        _state.value = LinkState.Failed("Pairing failed: check the code, and that ADD PHONE is on")
                    }
                }
            }
        }
        ContextCompat.registerReceiver(
            context, receiver, IntentFilter(BluetoothDevice.ACTION_BOND_STATE_CHANGED),
            ContextCompat.RECEIVER_EXPORTED,
        )
        if (!dev.createBond()) {
            runCatching { context.unregisterReceiver(receiver) }
            _state.value = LinkState.Failed("Android refused to start pairing")
        }
    }

    @Suppress("DEPRECATION")
    private fun deviceExtra(i: Intent): BluetoothDevice? =
        if (Build.VERSION.SDK_INT >= 33) i.getParcelableExtra(BluetoothDevice.EXTRA_DEVICE, BluetoothDevice::class.java)
        else i.getParcelableExtra(BluetoothDevice.EXTRA_DEVICE)

    // --------------------------------------------------------- connecting --

    private fun connect(dev: BluetoothDevice) {
        retryJob?.cancel()
        closeGatt()
        attempt++
        _state.value = LinkState.Connecting(attempt)
        gatt = dev.connectGatt(context, false, callback, BluetoothDevice.TRANSPORT_LE)
    }

    private fun closeGatt() {
        runJob?.cancel()
        runJob = null
        val wasSignedIn = signedIn
        signedIn = false
        pending?.complete(null)
        pending = null
        gatt?.let { runCatching { it.disconnect() }; runCatching { it.close() } }
        gatt = null
        if (wasSignedIn) listener.onLinkDown()
    }

    private fun linkLost(why: String) {
        Log.i(TAG, "link lost: $why")
        closeGatt()
        if (!wanted) return
        if (_state.value is LinkState.PairAgain || _state.value is LinkState.Failed) return
        val wait = BACKOFF_S[minOf(attempt, BACKOFF_S.size - 1)]
        retryJob = scope.launch {
            for (s in wait downTo 1) {
                _state.value = LinkState.Waiting(s)
                delay(1000)
            }
            connectBonded()
        }
    }

    private val callback = object : BluetoothGattCallback() {
        override fun onConnectionStateChange(g: BluetoothGatt, status: Int, newState: Int) {
            if (g !== gatt) return
            if (status == BluetoothGatt.GATT_SUCCESS && newState == BluetoothProfile.STATE_CONNECTED) {
                runJob = scope.launch { signIn(g) }
            } else {
                // 133 (GATT_ERROR) lands here too: close, back off, try again.
                scope.launch { linkLost("state $newState status $status") }
            }
        }

        override fun onMtuChanged(g: BluetoothGatt, mtu: Int, status: Int) = done("mtu", status)
        override fun onServicesDiscovered(g: BluetoothGatt, status: Int) = done("discover", status)
        override fun onDescriptorWrite(g: BluetoothGatt, d: BluetoothGattDescriptor, status: Int) = done("desc", status)
        override fun onCharacteristicWrite(g: BluetoothGatt, c: BluetoothGattCharacteristic, status: Int) = done("write", status)

        override fun onCharacteristicRead(g: BluetoothGatt, c: BluetoothGattCharacteristic, value: ByteArray, status: Int) =
            done("read", status, value)

        @Deprecated("Deprecated in Java")
        @Suppress("DEPRECATION")
        override fun onCharacteristicRead(g: BluetoothGatt, c: BluetoothGattCharacteristic, status: Int) {
            if (Build.VERSION.SDK_INT < 33) done("read", status, c.value)
        }

        override fun onCharacteristicChanged(g: BluetoothGatt, c: BluetoothGattCharacteristic, value: ByteArray) =
            incoming(c, value)

        @Deprecated("Deprecated in Java")
        @Suppress("DEPRECATION")
        override fun onCharacteristicChanged(g: BluetoothGatt, c: BluetoothGattCharacteristic) {
            if (Build.VERSION.SDK_INT < 33) incoming(c, c.value ?: return)
        }
    }

    private fun done(kind: String, status: Int, value: Any? = Unit) {
        val p = pending ?: return
        if (kind != pendingKind) return
        pending = null
        p.complete(if (status == BluetoothGatt.GATT_SUCCESS) value ?: Unit else null)
    }

    private fun incoming(c: BluetoothGattCharacteristic, value: ByteArray) {
        val copy = value.copyOf()
        when (c.uuid) {
            PhoneLink.SESSION -> session.trySend(copy)
            PhoneLink.STATUS -> if (signedIn) scope.launch { listener.onStatus(copy) }
        }
    }

    // ------------------------------------------------- one op at a time --

    /** Runs one GATT operation and waits for its callback. null = failed or timed out. */
    private suspend fun op(kind: String, start: () -> Boolean): Any? = opLock.withLock {
        val d = CompletableDeferred<Any?>()
        pending = d
        pendingKind = kind
        if (!start()) {
            pending = null
            return@withLock null
        }
        withTimeoutOrNull(OP_TIMEOUT_MS) { d.await() }.also { if (pending === d) pending = null }
    }

    private fun chr(g: BluetoothGatt, uuid: java.util.UUID) = g.getService(PhoneLink.SERVICE)?.getCharacteristic(uuid)

    @Suppress("DEPRECATION")
    private suspend fun write(g: BluetoothGatt, uuid: java.util.UUID, value: ByteArray): Boolean {
        val c = chr(g, uuid) ?: return false
        return op("write") {
            if (Build.VERSION.SDK_INT >= 33) {
                g.writeCharacteristic(c, value, BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT) == BluetoothGatt.GATT_SUCCESS
            } else {
                c.writeType = BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT
                c.value = value
                g.writeCharacteristic(c)
            }
        } != null
    }

    @Suppress("DEPRECATION")
    private suspend fun subscribe(g: BluetoothGatt, uuid: java.util.UUID, indicate: Boolean): Boolean {
        val c = chr(g, uuid) ?: return false
        if (!g.setCharacteristicNotification(c, true)) return false
        val d = c.getDescriptor(PhoneLink.CCCD) ?: return false
        val v = if (indicate) BluetoothGattDescriptor.ENABLE_INDICATION_VALUE else BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE
        // Android sometimes refuses the first CCCD write just after a reconnect
        // (phone_test.py sees the same on Windows): try three times.
        repeat(3) {
            val ok = op("desc") {
                if (Build.VERSION.SDK_INT >= 33) g.writeDescriptor(d, v) == BluetoothGatt.GATT_SUCCESS
                else { d.value = v; g.writeDescriptor(d) }
            } != null
            if (ok) return true
            delay(1000)
        }
        return false
    }

    @Suppress("DEPRECATION")
    private suspend fun read(g: BluetoothGatt, uuid: java.util.UUID): ByteArray? {
        val c = chr(g, uuid) ?: return null
        return op("read") { g.readCharacteristic(c) } as? ByteArray
    }

    // ------------------------------------------------------------ sign-in --

    private suspend fun signIn(g: BluetoothGatt) {
        _state.value = LinkState.SigningIn
        while (session.tryReceive().isSuccess) { /* drop anything left from the last link */ }
        op("mtu") { g.requestMtu(247) }   // best effort: every message fits the default 20 bytes
        if (op("discover") { g.discoverServices() } == null || g.getService(PhoneLink.SERVICE) == null) {
            return linkLost("no Firefly service")
        }
        _info.value = read(g, PhoneLink.INFO)?.toString(Charsets.UTF_8)
        if (!subscribe(g, PhoneLink.SESSION, indicate = true)) return linkLost("session subscribe")
        if (!write(g, PhoneLink.SESSION, PhoneLink.hello())) return linkLost("hello")

        while (true) {
            val m = withTimeoutOrNull(SESSION_TIMEOUT_MS) { session.receive() } ?: return linkLost("no session reply")
            when (val s = PhoneLink.decodeSession(m)) {
                is PhoneLink.Session.Challenge -> {
                    val secret = secrets.load() ?: return pairAgain(
                        "This phone has no app secret for the coach (reinstalled?). Forget the coach and pair again.",
                    )
                    if (!write(g, PhoneLink.SESSION, PhoneLink.answerMessage(secret, s.bytes))) return linkLost("answer")
                }
                is PhoneLink.Session.Reply -> when (s.result) {
                    PhoneLink.Result.NEED_SECRET -> {
                        val secret = ByteArray(PhoneLink.SECRET_LEN).also { SecureRandom().nextBytes(it) }
                        secrets.save(secret)
                        if (!write(g, PhoneLink.SESSION, PhoneLink.setSecret(secret))) return linkLost("set secret")
                    }
                    PhoneLink.Result.OK -> return signedIn(g)
                    PhoneLink.Result.PAIR_AGAIN -> return pairAgain(
                        "The pairing is more than 10 minutes old and no app secret was set. Forget the coach and pair again.",
                    )
                    PhoneLink.Result.WRONG -> return pairAgain(
                        "The coach did not accept this phone's app secret. Forget the coach and pair again.",
                    )
                    PhoneLink.Result.OLD_PROTOCOL -> return fail("The coach needs a newer version of this app.")
                    PhoneLink.Result.LAPTOP_OK -> return pairAgain("This pairing was made as a laptop. Forget the coach and pair again.")
                    else -> return linkLost("session refused (${s.raw})")
                }
                null -> Log.w(TAG, "unexpected session message, ${m.size} bytes")
            }
        }
    }

    private suspend fun signedIn(g: BluetoothGatt) {
        listener.onSignedIn()
        signedIn = true
        if (!subscribe(g, PhoneLink.STATUS, indicate = false)) return linkLost("status subscribe")
        // The hub streams nothing until SYNC (hub v2.17): a kept subscription from an
        // earlier run is no sign that this run is ready.
        if (!write(g, PhoneLink.COMMAND, PhoneLink.sync())) return linkLost("sync")
        val now = System.currentTimeMillis()
        write(g, PhoneLink.COMMAND, PhoneLink.time(now / 1000, TimeZone.getDefault().getOffset(now) / 60000))
        attempt = 0
        _state.value = LinkState.Ready
    }

    private fun pairAgain(why: String) {
        _state.value = LinkState.PairAgain(why)
        closeGatt()
    }

    private fun fail(why: String) {
        _state.value = LinkState.Failed(why)
        closeGatt()
    }

    companion object {
        private const val TAG = "FireflyBle"
        private const val OP_TIMEOUT_MS = 10_000L
        private const val SESSION_TIMEOUT_MS = 10_000L
        private const val SCAN_MS = 20_000L
        private val BACKOFF_S = intArrayOf(1, 1, 2, 5, 10, 30)

        fun requiredPermissions(): List<String> =
            if (Build.VERSION.SDK_INT >= 31) {
                listOf(Manifest.permission.BLUETOOTH_SCAN, Manifest.permission.BLUETOOTH_CONNECT)
            } else {
                listOf(Manifest.permission.ACCESS_FINE_LOCATION)
            }
    }
}
