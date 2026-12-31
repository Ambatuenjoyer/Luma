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
class Link(first: Pairing, private val moved: (Pairing) -> Unit) {
    private val now = MutableStateFlow(Seen())
    val seen: StateFlow<Seen> = now
    @Volatile var core = Core(first); private set
    private val hurry = Channel<Unit>(Channel.CONFLATED)

    /** Try now instead of at the end of the pause, for example after waking the PC. */
    fun retry() { hurry.trySend(Unit) }

    private fun become(status: Status) {
        if (now.value.status != status) now.value = now.value.copy(status = status)
    }

    suspend fun run() {
        var failures = 0
        while (true) {
            when (val end = follow()) {
                Status.Online -> failures = 0
                else -> { become(end); failures++ }
            }
            if (now.value.status == Status.Online) become(Status.Connecting)
            // The router may have given the PC another address. Its certificate tells it apart from everything else.
            if (failures == 3 || failures > 0 && failures % 20 == 0) search()
            withTimeoutOrNull(pause(failures)) { hurry.receive() }
        }
    }

    private suspend fun search() {
        val old = core.pairing
        for (address in scan(near(old.address))) {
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
