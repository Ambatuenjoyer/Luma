package luma.link

import kotlinx.coroutines.*
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.serialization.json.*
import okhttp3.Response
import okhttp3.WebSocket
import okhttp3.WebSocketListener

enum class Status { Connecting, Online, Offline, Refused, OtherPc }

/**
 * [state] is the last one received. While [status] is not Online it is old, and the screens say so.
 * [skew] is how far this device's clock is ahead of the PC's, in milliseconds.
 */
data class Seen(val status: Status = Status.Connecting, val state: JsonElement? = null, val skew: Long = 0)

/**
 * Follows one PC for as long as [run] runs: connects, takes the snapshot and every event after it,
 * and starts over when the connection ends.
 */
class Link(first: Pairing, private val ear: Int = PORT, private val moved: (Pairing) -> Unit) {
    private val now = MutableStateFlow(Seen())
    val seen: StateFlow<Seen> = now
    @Volatile var core = Core(first); private set
    private val hurry = Channel<Unit>(Channel.CONFLATED)

    // When this PC last said by itself that it is awake.
    @Volatile private var heard = 0L
    @Volatile private var elsewhere: String? = null
    @Volatile private var asleep = false

    /** The PC was told to sleep. A connection attempt could wake it again, so from now on this only listens. */
    fun slept() { asleep = true; quietAt = System.nanoTime() }
    private var quietAt = 0L

    /** Somebody is at the tablet. Where the PC's calls do not arrive, that is the only sign that it may be awake again. */
    fun touched() { if (asleep && heard == 0L && System.nanoTime() - quietAt > 60_000_000_000) retry() }

    /** Try now instead of at the end of the pause, for example after waking the PC. */
    fun retry() { asleep = false; hurry.trySend(Unit) }

    private fun become(status: Status) {
        if (now.value.status != status) now.value = now.value.copy(status = status)
    }

    suspend fun run() = coroutineScope {
        val listening = launch(Dispatchers.IO) { listen() }
        try { connect() } finally { listening.cancel() }
    }

    /**
     * Core tells the network every ten seconds that it is there. Some network cards wake the PC for any connection attempt,
     * so once these calls have arrived here, a PC that has gone quiet is left alone until the next one.
     */
    private suspend fun listen() = runCatching {
        java.net.DatagramSocket(null).use { socket ->
            socket.reuseAddress = true
            socket.bind(java.net.InetSocketAddress(ear))
            socket.soTimeout = 1000
            val packet = java.net.DatagramPacket(ByteArray(200), 200)
            while (currentCoroutineContext().isActive) {
                packet.length = 200
                try { socket.receive(packet) } catch (e: java.net.SocketTimeoutException) { continue }
                if (String(packet.data, 0, packet.length) != "luma-core 1 ${core.pairing.pin}") continue
                heard = System.nanoTime()
                elsewhere = packet.address.hostAddress
                // Core may have said it just before it fell asleep.
                if (asleep && now.value.status == Status.Online) continue
                asleep = false
                if (now.value.status != Status.Online) hurry.trySend(Unit)
            }
        }
    }

    private fun quiet() = heard != 0L && System.nanoTime() - heard > 35_000_000_000

    private suspend fun connect() {
        var failures = 0
        while (true) {
            if (asleep) {
                become(Status.Offline)
                hurry.receive()
                continue
            }
            when (val end = follow()) {
                Status.Online -> failures = 0
                else -> { become(end); failures++ }
            }
            if (now.value.status == Status.Online) become(Status.Connecting)
            if (quiet()) {
                become(Status.Offline)
                hurry.receive()
                continue
            }
            // The router may have given the PC another address. Its certificate tells it apart from everything else.
            if (failures == 3 || failures > 0 && failures % 20 == 0) search()
            withTimeoutOrNull(pause(failures)) { hurry.receive() }
        }
    }

    private suspend fun search() {
        val old = core.pairing
        val own = old.address.substringBefore(':')
        val said = elsewhere?.takeIf { it != own }
        for (address in if (said != null) listOf(said) else scan(near(own))) {
            if (address == old.address) continue
            val next = Core(old.copy(address = address))
            val right = runCatching { next.get("state") }.isSuccess
            if (right) {
                core.close()
                core = next
                moved(next.pairing)
                hurry.trySend(Unit)
                return
            }
            next.close()
        }
    }

    /** Returns Online if there was a connection that ended, otherwise why there was none. */
    private suspend fun follow(): Status {
        val frames = Channel<Any>(Channel.UNLIMITED)
        val socket = core.events(object : WebSocketListener() {
            override fun onMessage(webSocket: WebSocket, text: String) { frames.trySend(text) }
            override fun onClosing(webSocket: WebSocket, code: Int, reason: String) { frames.trySend(Status.Offline) }
            override fun onClosed(webSocket: WebSocket, code: Int, reason: String) { frames.trySend(Status.Offline) }
            override fun onFailure(webSocket: WebSocket, t: Throwable, response: Response?) {
                val other = generateSequence(t) { it.cause }.any { it.message == "another_certificate" }
                frames.trySend(if (response?.code == 401) Status.Refused else if (other) Status.OtherPc else Status.Offline)
            }
        })
        var revision = -1L
        var connected = false
        try {
            for (frame in frames) {
                if (frame is Status) return if (connected) Status.Online else frame
                val event = Json.parseToJsonElement(frame as String)
                val next = event["revision"].long ?: continue
                // A snapshot starts the count again, everything else only moves forward.
                if (event["event"].text != "snapshot" && next <= revision) continue
                revision = next
                connected = true
                // This event leaves the PC right after measuring, so its time is the PC's present.
                val skew = event["state"]["hardware"]["at"].long.takeIf { event["event"].text == "hardware.updated" }
                    ?.let { System.currentTimeMillis() - it } ?: now.value.skew
                now.value = Seen(Status.Online, event["state"], skew)
                remember(event["state"])
            }
        } catch (e: kotlinx.serialization.SerializationException) {
            // Not Core's language. The next attempt starts clean.
        } finally { socket.cancel() }
        return if (connected) Status.Online else Status.Offline
    }

    // What waking needs has to be here before the PC is gone.
    private fun remember(state: JsonElement?) {
        val old = core.pairing
        val wake = state["host"]["wake"]
        val next = old.copy(name = state["host"]["name"].text ?: old.name, mac = wake["mac"].text ?: old.mac, broadcast = wake["broadcast"].text ?: old.broadcast)
        if (next != old) { core.pairing = next; moved(next) }
    }

    fun close() = core.close()

    companion object {
        /** 1, 2, 4 … 30 seconds. */
        internal fun pause(failures: Int) = (500L shl failures.coerceIn(1, 6)).coerceAtMost(30_000)
    }
}
