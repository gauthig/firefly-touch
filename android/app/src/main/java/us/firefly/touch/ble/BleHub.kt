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
import android.os.SystemClock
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
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withTimeoutOrNull
import us.firefly.touch.logic.CommandQueue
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
 *                  a snapshot and every change. SYNC again every 60 s.
 *
 * Android's GATT runs one operation at a time, so every operation here goes through
 * [op], which holds a mutex and waits for the matching callback (10 s timeout).
 * Commands go through a bounded [CommandQueue] drained by one writer. A lost link, a
 * timeout or GATT error 133 closes the GATT object and reconnects with backoff (1, 1,
 * 2, 5, 10, 30 s); pairing problems stop the retries and ask the owner instead.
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

    private val prefs = context.getSharedPreferences("hub", Context.MODE_PRIVATE)
    private val adapter: BluetoothAdapter? =
        (context.getSystemService(Context.BLUETOOTH_SERVICE) as? BluetoothManager)?.adapter

    private var gatt: BluetoothGatt? = null
    private var runJob: Job? = null
    private var retryJob: Job? = null
    private var writerJob: Job? = null
    private var syncJob: Job? = null
    private var attempt = 0
    private var wanted = false
    @Volatile private var signedIn = false

    /** Reconnecting after a lost link (header: NO CONNECTION), not a first start. */
    private var afterLoss = false

    /** This GATT reached CONNECTED / got any session reply. */
    private var linkUp = false
    private var gotReply = false

    /** Consecutive links that failed like a forgotten bond, before any session reply. */
    private var authFailures = 0

    /** BluetoothGatt.refresh() tried once for a missing service (S5). */
    private var refreshed = false

    @Volatile private var mtu = DEFAULT_MTU
    @Volatile private var mtuStatus = STATUS_NOT_STARTED

    private val opLock = Mutex()
    @Volatile private var pending: CompletableDeferred<Any?>? = null
    @Volatile private var pendingKind: String = ""
    @Volatile private var lastStatus = 0
    private val session = Channel<ByteArray>(Channel.UNLIMITED)

    private val queue = CommandQueue(QUEUE_MAX)
    private val wake = Channel<Unit>(Channel.CONFLATED)

    // ------------------------------------------------------------ public --

    override fun start() {
        when (val s = _state.value) {
            is LinkState.Connecting, is LinkState.SigningIn, LinkState.Ready -> if (gatt != null) return
            LinkState.Scanning, LinkState.Bonding, LinkState.Removing, LinkState.Removed, is LinkState.PairAgain -> return
            LinkState.StillBonded -> {
                // Back from Android's Bluetooth settings: has the owner unpaired it?
                if (bondedHub() == null) _state.value = LinkState.Removed
                return
            }
            else -> if (s is LinkState.Waiting && retryJob?.isActive == true) return
        }
        if (retryJob?.isActive == true) return
        wanted = true
        connectBonded()
    }

    override fun stop() {
        wanted = false
        retryJob?.cancel()
        stopScan()
        closeGatt()
        afterLoss = false
        if (_state.value !is LinkState.PairAgain && _state.value != LinkState.StillBonded) _state.value = LinkState.Idle
    }

    override fun pair() {
        if (!ready()) return
        wanted = true
        retryJob?.cancel()
        closeGatt()
        authFailures = 0
        afterLoss = false
        val dev = bondedHub()
        when {
            dev == null -> scanThenBond()
            secrets.load() != null -> connect(dev)
            // A bond this app has no secret for cannot sign in: never reuse it.
            else -> {
                _state.value = LinkState.Removing
                scope.launch { if (removeBond(dev)) scanThenBond() else _state.value = LinkState.StillBonded }
            }
        }
    }

    override fun cancelPairing() {
        stopScan()
        bondTimeout?.cancel()
        bondReceiver?.let { runCatching { context.unregisterReceiver(it) } }
        bondReceiver = null
        bondingDev?.let { d -> runCatching { d.javaClass.getMethod("cancelBondProcess").invoke(d) } }
        bondingDev = null
        _state.value = LinkState.NotPaired
    }

    override fun send(command: ByteArray): Boolean {
        if (gatt == null || !signedIn) return false
        val ok = synchronized(queue) { queue.add(command) }
        if (ok) wake.trySend(Unit)
        return ok
    }

    override fun resync() {
        send(PhoneLink.sync())
    }

    override fun forget(thenPair: Boolean) {
        wanted = false
        retryJob?.cancel()
        stopScan()
        val dev = bondedHub()
        closeGatt()
        secrets.clear()
        prefs.edit().remove(K_ADDRESS).apply()
        afterLoss = false
        authFailures = 0
        if (dev == null) {
            _state.value = LinkState.Removed
            if (thenPair) pair()
            return
        }
        _state.value = LinkState.Removing
        scope.launch {
            if (!removeBond(dev)) {
                _state.value = LinkState.StillBonded
            } else if (thenPair) {
                pair()
            } else {
                _state.value = LinkState.Removed
            }
        }
    }

    /**
     * removeBond() is not public API; it has worked since API 19 and is what the
     * Settings app calls. Wait up to 5 s for Android to confirm; false = still bonded.
     */
    private suspend fun removeBond(dev: BluetoothDevice): Boolean {
        runCatching { dev.javaClass.getMethod("removeBond").invoke(dev) }
        repeat(20) {
            if (dev.bondState == BluetoothDevice.BOND_NONE) return true
            delay(250)
        }
        return dev.bondState == BluetoothDevice.BOND_NONE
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

    /** The bonded hub: by the address saved at bonding, else by name. */
    private fun bondedHub(): BluetoothDevice? {
        val bonded = runCatching { adapter?.bondedDevices }.getOrNull() ?: return null
        prefs.getString(K_ADDRESS, null)?.let { a -> bonded.firstOrNull { it.address == a }?.let { return it } }
        return bonded.firstOrNull { it.name == PhoneLink.HUB_NAME }
    }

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
    private var bondReceiver: BroadcastReceiver? = null
    private var bondTimeout: Job? = null
    private var bondingDev: BluetoothDevice? = null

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
                _state.value = LinkState.Failed("Bluetooth scan failed ($errorCode). Turn Bluetooth off and on, then try again.")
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
                _state.value = LinkState.Failed(
                    "The coach was not found. Is ADD on, on the MAIN CABINET screen, and is the phone near the coach?",
                )
            }
        }
    }

    private fun stopScan() {
        scanCb?.let { runCatching { adapter?.bluetoothLeScanner?.stopScan(it) } }
        scanCb = null
    }

    private fun bond(dev: BluetoothDevice) {
        if (dev.bondState == BluetoothDevice.BOND_BONDED && secrets.load() != null) {
            connect(dev)
            return
        }
        _state.value = LinkState.Bonding
        bondingDev = dev
        val receiver = object : BroadcastReceiver() {
            override fun onReceive(c: Context, i: Intent) {
                val d = deviceExtra(i) ?: return
                if (d.address != dev.address) return
                bondResult(d, i.getIntExtra(BluetoothDevice.EXTRA_BOND_STATE, BluetoothDevice.ERROR))
            }
        }
        bondReceiver = receiver
        // ACTION_BOND_STATE_CHANGED comes from the Bluetooth process, not the system
        // server: a NOT_EXPORTED receiver never hears it (Galaxy Z Fold, Android 17,
        // 2027-01-01: the bond completed and the app waited on). Hence EXPORTED, and
        // the poll below in case a vendor build drops the broadcast anyway.
        ContextCompat.registerReceiver(
            context, receiver, IntentFilter(BluetoothDevice.ACTION_BOND_STATE_CHANGED),
            ContextCompat.RECEIVER_EXPORTED,
        )
        bondTimeout = scope.launch {
            val until = SystemClock.elapsedRealtime() + BOND_MS
            var seenBonding = false
            while (_state.value == LinkState.Bonding && SystemClock.elapsedRealtime() < until) {
                delay(500)
                when (dev.bondState) {
                    BluetoothDevice.BOND_BONDING -> seenBonding = true
                    BluetoothDevice.BOND_BONDED -> bondResult(dev, BluetoothDevice.BOND_BONDED)
                    BluetoothDevice.BOND_NONE -> if (seenBonding) bondResult(dev, BluetoothDevice.BOND_NONE)
                }
            }
            if (_state.value == LinkState.Bonding) {
                cancelPairing()
                _state.value = LinkState.Failed("No code entered in time. Start again on MAIN CABINET.")
            }
        }
        if (!dev.createBond()) {
            endBonding()
            _state.value = LinkState.Failed("Android refused to start pairing. Turn Bluetooth off and on, then try again.")
        }
    }

    /** The broadcast and the poll both land here; whichever comes first wins. */
    private fun bondResult(d: BluetoothDevice, state: Int) {
        if (_state.value != LinkState.Bonding) return
        when (state) {
            BluetoothDevice.BOND_BONDED -> {
                endBonding()
                // A new bond: any secret from an older pairing is worthless.
                secrets.clear()
                prefs.edit().putString(K_ADDRESS, d.address).apply()
                connect(d)
            }
            BluetoothDevice.BOND_NONE -> {
                endBonding()
                _state.value = LinkState.Failed(
                    "Pairing failed. Check the code, and that ADD is on, on the MAIN CABINET screen.",
                )
            }
        }
    }

    private fun endBonding() {
        bondTimeout?.cancel()
        bondReceiver?.let { runCatching { context.unregisterReceiver(it) } }
        bondReceiver = null
        bondingDev = null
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
        linkUp = false
        gotReply = false
        _state.value = LinkState.Connecting(attempt, afterLoss)
        gatt = dev.connectGatt(context, false, callback, BluetoothDevice.TRANSPORT_LE)
    }

    private fun closeGatt() {
        runJob?.cancel()
        runJob = null
        writerJob?.cancel()
        writerJob = null
        syncJob?.cancel()
        syncJob = null
        synchronized(queue) { queue.clear() }
        val wasSignedIn = signedIn
        signedIn = false
        pending?.complete(null)
        pending = null
        gatt?.let { runCatching { it.disconnect() }; runCatching { it.close() } }
        gatt = null
        if (wasSignedIn) listener.onLinkDown()
    }

    /**
     * The link is gone. [authLike]: it failed the way a link with a forgotten bond
     * fails, before the hub said anything; three in a row means pair again.
     */
    private fun linkLost(why: String, authLike: Boolean = false) {
        Log.i(TAG, "link lost: $why")
        closeGatt()
        if (!wanted) return
        val s = _state.value
        if (s is LinkState.PairAgain || s is LinkState.Failed || s == LinkState.StillBonded) return
        if (authLike && ++authFailures >= AUTH_FAILURES_MAX) {
            authFailures = 0
            pairAgain("The coach no longer knows this phone. Pair it again from the MAIN CABINET screen.")
            return
        }
        afterLoss = true
        val wait = BACKOFF_S[minOf(attempt, BACKOFF_S.size - 1)]
        retryJob = scope.launch {
            for (sec in wait downTo 1) {
                _state.value = LinkState.Waiting(sec)
                delay(1000)
            }
            connectBonded()
        }
    }

    private val callback = object : BluetoothGattCallback() {
        override fun onConnectionStateChange(g: BluetoothGatt, status: Int, newState: Int) {
            if (g !== gatt) return
            if (status == BluetoothGatt.GATT_SUCCESS && newState == BluetoothProfile.STATE_CONNECTED) {
                linkUp = true
                runJob = scope.launch { signIn(g) }
            } else {
                // 133 (GATT_ERROR) lands here too: close, back off, try again. HCI 0x05
                // (authentication failure) / 0x06 (key missing) and a drop after connecting
                // but before any session reply are what a bond the hub forgot looks like.
                val authLike = status == HCI_AUTH_FAILURE || status == HCI_KEY_MISSING || (linkUp && !gotReply)
                scope.launch { linkLost("state $newState status $status", authLike) }
            }
        }

        override fun onMtuChanged(g: BluetoothGatt, mtu: Int, status: Int) {
            if (status == BluetoothGatt.GATT_SUCCESS) this@BleHub.mtu = mtu
            mtuStatus = status
            done("mtu", status)
        }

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
        lastStatus = status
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
        lastStatus = STATUS_NOT_STARTED
        if (!start()) {
            pending = null
            return@withLock null
        }
        withTimeoutOrNull(OP_TIMEOUT_MS) { d.await() }.also { if (pending === d) pending = null }
    }

    private fun chr(g: BluetoothGatt, uuid: java.util.UUID) = g.getService(PhoneLink.SERVICE)?.getCharacteristic(uuid)

    /** Writes and returns the GATT status (0 = success; [STATUS_NOT_STARTED] = never went out). */
    @Suppress("DEPRECATION")
    private suspend fun write(g: BluetoothGatt, uuid: java.util.UUID, value: ByteArray): Int {
        val c = chr(g, uuid) ?: return STATUS_NOT_STARTED
        val r = op("write") {
            if (Build.VERSION.SDK_INT >= 33) {
                g.writeCharacteristic(c, value, BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT) == BluetoothGatt.GATT_SUCCESS
            } else {
                c.writeType = BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT
                c.value = value
                g.writeCharacteristic(c)
            }
        }
        return if (r != null) BluetoothGatt.GATT_SUCCESS else lastStatus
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

    private fun hasAll(g: BluetoothGatt) =
        listOf(PhoneLink.INFO, PhoneLink.SESSION, PhoneLink.COMMAND, PhoneLink.STATUS).all { chr(g, it) != null }

    /** Drops Android's cached service table (not public API; used once per failure run). */
    private fun refreshCache(g: BluetoothGatt) =
        runCatching { g.javaClass.getMethod("refresh").invoke(g) as? Boolean }.getOrNull() == true

    private fun isAuthStatus(s: Int) = s == GATT_INSUF_AUTHENTICATION || s == GATT_INSUF_ENCRYPTION || s == GATT_AUTH_FAIL

    // ------------------------------------------------------------ sign-in --

    private suspend fun signIn(g: BluetoothGatt) {
        _state.value = LinkState.SigningIn(afterLoss)
        while (session.tryReceive().isSuccess) { /* drop anything left from the last link */ }
        // Android does its own work on a new link to a bonded device (encryption, its
        // own MTU exchange, reading the server's features). A request sent in the middle
        // of that sometimes got no answer and cost a 10 s timeout and a reconnect
        // (Galaxy Z Fold, Android 17). Let the link settle first.
        delay(SETTLE_MS)
        if (g !== gatt) return
        // The largest message is SET_SECRET / ANSWER (33 bytes) plus 3 of ATT header:
        // the default MTU of 23 cannot carry it, so a bigger MTU is required.
        // Android 14+ agrees the MTU itself as the link comes up, and then refuses a
        // second exchange: status 6 (REQUEST_NOT_SUPPORTED) with a meaningless 23
        // (Galaxy Z Fold, Android 17, 2027-01-01: every reconnect failed here). Only
        // an exchange that SUCCEEDED with a small MTU is a reason to give up.
        mtu = DEFAULT_MTU
        mtuStatus = STATUS_NOT_STARTED
        op("mtu") { g.requestMtu(247) }
        if (mtuStatus == BluetoothGatt.GATT_SUCCESS && mtu < MIN_MTU) {
            return fail("This phone's Bluetooth would only send $mtu-byte messages; the coach needs $MIN_MTU. Turn Bluetooth off and on, then try again.")
        }
        if (op("discover") { g.discoverServices() } == null) return linkLost("discover")
        if (!hasAll(g)) {
            // A stale service table from an older hub firmware: refresh it once, then retry.
            if (refreshed || !refreshCache(g)) return linkLost("no Firefly service")
            refreshed = true
            delay(500)
            if (op("discover") { g.discoverServices() } == null || !hasAll(g)) return linkLost("no Firefly service after refresh")
        }
        // No read of INFO here: a request that goes unanswered leaves Android refusing
        // every later one ("prior command is not finished") until it times out, and the
        // hub's version already comes in LINK. INFO is for generic tools (nRF Connect).
        if (!subscribe(g, PhoneLink.SESSION, indicate = true)) return linkLost("session subscribe")
        write(g, PhoneLink.SESSION, PhoneLink.hello()).let { if (it != 0) return linkLost("hello, status $it", isAuthStatus(it)) }

        while (true) {
            val m = withTimeoutOrNull(SESSION_TIMEOUT_MS) { session.receive() } ?: return linkLost("no session reply", authLike = !gotReply)
            gotReply = true
            authFailures = 0
            when (val s = PhoneLink.decodeSession(m)) {
                is PhoneLink.Session.Challenge -> {
                    val secret = secrets.load() ?: return pairAgain(
                        "This phone has lost its key for the coach (was the app reinstalled?). Pair it again from the MAIN CABINET screen.",
                    )
                    if (write(g, PhoneLink.SESSION, PhoneLink.answerMessage(secret, s.bytes)) != 0) return linkLost("answer")
                }
                is PhoneLink.Session.Reply -> when (s.result) {
                    PhoneLink.Result.NEED_SECRET -> {
                        val secret = ByteArray(PhoneLink.SECRET_LEN).also { SecureRandom().nextBytes(it) }
                        if (!secrets.save(secret)) {
                            return fail("This phone couldn't store the coach's key safely (Android Keystore). Restart the phone, then pair again.")
                        }
                        if (write(g, PhoneLink.SESSION, PhoneLink.setSecret(secret)) != 0) return linkLost("set secret")
                    }
                    PhoneLink.Result.OK -> return signedIn(g)
                    PhoneLink.Result.PAIR_AGAIN -> return pairAgain(
                        "The coach no longer accepts this pairing. Pair it again from the MAIN CABINET screen.",
                    )
                    PhoneLink.Result.WRONG -> return pairAgain(
                        "The coach did not accept this phone's key. Pair it again from the MAIN CABINET screen.",
                    )
                    PhoneLink.Result.OLD_PROTOCOL -> return fail("The coach needs a newer version of this app.")
                    PhoneLink.Result.LAPTOP_OK -> return pairAgain(
                        "This phone was paired as a laptop. Pair it again from the MAIN CABINET screen.",
                    )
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
        if (write(g, PhoneLink.COMMAND, PhoneLink.sync()) != 0) return linkLost("sync")
        val now = System.currentTimeMillis()
        write(g, PhoneLink.COMMAND, PhoneLink.time(now / 1000, TimeZone.getDefault().getOffset(now) / 60000))
        attempt = 0
        afterLoss = false
        refreshed = false
        g.device?.address?.let { prefs.edit().putString(K_ADDRESS, it).apply() }
        _state.value = LinkState.Ready
        writerJob = scope.launch { writer(g) }
        syncJob = scope.launch {
            while (isActive) {
                delay(SYNC_EVERY_MS)
                send(PhoneLink.sync())
            }
        }
    }

    /** Drains the command queue, one write at a time. */
    private suspend fun writer(g: BluetoothGatt) {
        while (true) {
            wake.receive()
            while (true) {
                val c = synchronized(queue) { queue.poll() } ?: break
                val st = write(g, PhoneLink.COMMAND, c)
                if (st == 0) continue
                Log.w(TAG, "command 0x%02x not written, status %d".format(c[0].toInt() and 0xFF, st))
                listener.onCommandFailed(c)
                if (st == GATT_INSUF_AUTHORIZATION) {
                    // The hub no longer counts this link as signed in: sign in again on it.
                    resignIn(g)
                    return
                }
            }
        }
    }

    private fun resignIn(g: BluetoothGatt) {
        if (g !== gatt) return
        syncJob?.cancel()
        synchronized(queue) { queue.clear() }
        if (signedIn) {
            signedIn = false
            listener.onLinkDown()
        }
        gotReply = false
        runJob?.cancel()
        runJob = scope.launch { signIn(g) }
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
        private const val K_ADDRESS = "hub_address"
        private const val OP_TIMEOUT_MS = 10_000L
        private const val SETTLE_MS = 600L
        private const val SESSION_TIMEOUT_MS = 10_000L
        private const val SCAN_MS = 20_000L
        private const val BOND_MS = 120_000L
        private const val SYNC_EVERY_MS = 60_000L
        private const val QUEUE_MAX = 32
        private const val AUTH_FAILURES_MAX = 3
        private const val DEFAULT_MTU = 23
        private const val MIN_MTU = 36
        private const val STATUS_NOT_STARTED = -1
        private const val HCI_AUTH_FAILURE = 0x05
        private const val HCI_KEY_MISSING = 0x06
        private const val GATT_INSUF_AUTHENTICATION = 5
        private const val GATT_INSUF_AUTHORIZATION = 8
        private const val GATT_INSUF_ENCRYPTION = 15
        private const val GATT_AUTH_FAIL = 137
        private val BACKOFF_S = intArrayOf(1, 1, 2, 5, 10, 30)

        fun requiredPermissions(): List<String> =
            if (Build.VERSION.SDK_INT >= 31) {
                listOf(Manifest.permission.BLUETOOTH_SCAN, Manifest.permission.BLUETOOTH_CONNECT)
            } else {
                listOf(Manifest.permission.ACCESS_FINE_LOCATION)
            }
    }
}
