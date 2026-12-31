package luma.tablet

import android.app.Application
import android.content.Context
import android.os.Build
import android.provider.Settings
import androidx.compose.runtime.*
import androidx.compose.ui.graphics.asImageBitmap
import kotlinx.coroutines.*
import kotlinx.coroutines.flow.first
import kotlinx.serialization.json.JsonElement
import luma.link.*

class App : Application() {
    val hub by lazy { Hub(this, Store(this)) }
}

/** A line at the bottom of the screen. [good] is something the PC confirmed. */
data class Note(val text: String, val good: Boolean)

/** What the screens show and what they can ask for. Everything here runs on the main thread. */
class Hub(val context: Application, val store: Store) {
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main.immediate)
    private var following: Job? = null
    private var link: Link? = null
    private var visible = false

    var pairing by mutableStateOf(store.pairing); private set
    var seen by mutableStateOf(Seen())
    var deck by mutableStateOf(store.deck)
        private set
    var options by mutableStateOf(store.options)
        private set
    var note by mutableStateOf<Note?>(null)
    var games by mutableStateOf<List<Key>?>(null)
    var scripts by mutableStateOf<List<Key>>(emptyList())
    /** Buttons waiting for the PC, and the ones it has just confirmed. */
    val busy = mutableStateListOf<Key>()
    val done = mutableStateListOf<Key>()
    /** Since when the tablet tries to wake the PC. */
    var waking by mutableLongStateOf(0L)

    /** The question that is open on the PC, and why the last one led to nothing. */
    var asked by mutableStateOf<Asked?>(null)
        private set
    var asking by mutableStateOf(false); private set
    var refusal by mutableStateOf<LinkError?>(null)
    private var question: Job? = null
    /** Whether somebody has to say yes to sleep first. */
    var sleepy by mutableStateOf(false)
    var icon by mutableStateOf<Pair<String, androidx.compose.ui.graphics.ImageBitmap>?>(null); internal set
    // Without this many tablets drop what is sent to everybody, such as the PC's call that it is awake.
    private val calls by lazy {
        runCatching { (context.getSystemService(Context.WIFI_SERVICE) as android.net.wifi.WifiManager).createMulticastLock("luma").apply { setReferenceCounted(false) } }.getOrNull()
    }

    val scopes get() = pairing?.scopes.orEmpty()
    val covers = Covers(context)

    fun save(next: Deck) { deck = next; store.deck = next }
    fun save(next: Options) { options = next; store.options = next }

    /** Connected only while somebody can see it, so the PC measures less often and the battery lasts. */
    fun show(on: Boolean) {
        visible = on
        following?.cancel(); following = null
        val pair = pairing
        if (!on || pair == null) { calls?.release(); return }
        calls?.acquire()
        following = scope.launch {
            val own = link?.takeIf { it.core.pairing.id == pair.id } ?: Link(pair) { next -> scope.launch { remember(next) } }.also { link = it }
            launch(Dispatchers.Default) { own.run() }
            var before = Status.Connecting
            own.seen.collect {
                seen = it
                if (it.status == Status.Online && before != Status.Online) arrived()
                before = it.status
            }
        }
    }

    private fun remember(next: Pairing) {
        if (pairing?.id != next.id) return // Unpaired meanwhile.
        pairing = next; store.pairing = next
    }

    private fun arrived() {
        waking = 0
        scope.launch { runCatching { load() } }
    }

    private suspend fun load() {
        val core = link?.core ?: return
        games = core.get("games").items.mapNotNull { g -> g["id"].text?.let { Key(g["name"].text ?: it, "device-gamepad-2", "game.launch", it) } }
        scripts = core.get("scripts").items.mapNotNull { it.text }.map { Key(it.replace('_', ' ').replaceFirstChar(Char::uppercase), "terminal-2", "script.run", it) }
        // Agent may still be collecting. A first deck without lights and profiles would stay like that.
        if (deck == null) {
            withTimeoutOrNull(20_000) { snapshotFlow { seen.state }.first { it["modules"]["agent"].text == "ready" && it["outputs_at"] != null } }
            if (deck == null && seen.status == Status.Online) save(Deck.first(seen.state, scopes))
        }
    }

    suspend fun report(days: Int, game: String?): JsonElement =
        (link ?: throw LinkError("unreachable")).core.get("activity/report?days=$days" + (game?.let { "&game=" + android.net.Uri.encode(it) } ?: ""))

    fun retry() { link?.retry() }
    fun touched() { link?.touched() }

    /** The program's own icon from the PC, for what Steam has no picture of. */
    suspend fun fetchIcon(app: String) {
        if (icon?.first == app) return
        val text = runCatching { link?.core?.get("icon/" + android.net.Uri.encode(app)) }.getOrNull()["png"].text ?: return
        val data = android.util.Base64.decode(text, android.util.Base64.DEFAULT)
        android.graphics.BitmapFactory.decodeByteArray(data, 0, data.size)?.let { icon = app to it.asImageBitmap() }
    }

    /** Sleep needs a yes on the tablet, and once the right for it from the PC. */
    fun sleepPc() {
        sleepy = false
        val own = link ?: return
        if ("sleep" !in scopes) return askPc(own.core.pairing.address)
        val key = simple.last()
        if (key in busy) return
        busy += key
        scope.launch {
            try {
                own.core.run(key.command)
                own.slept()
                note = Note("The PC is going to sleep", true)
            } catch (e: LinkError) { note = Note("Sleep: ${words(e.code)}", false) } finally { busy -= key }
        }
    }

    fun press(key: Key) {
        if (key in busy) return
        if (key.op == "wake") return wakePc()
        if (key.op == "system.sleep") { sleepy = true; return }
        val core = link?.core ?: return
        busy += key
        scope.launch {
            try {
                core.run(key.command)
                done += key
                launch { delay(900); done -= key }
                if (key.op == "game.launch") note = Note("Steam is starting ${key.label}", true)
            } catch (e: LinkError) {
                note = Note("${key.label}: ${words(e.code)}", false)
            } finally { busy -= key }
        }
    }

    fun wakePc() {
        val pair = pairing ?: return
        val mac = pair.mac ?: run { note = Note(words("no_address"), false); return }
        waking = System.currentTimeMillis()
        note = null
        scope.launch {
            // The first packets can be lost while the network itself wakes up.
            repeat(6) {
                try { wake(mac, pair.broadcast) } catch (e: LinkError) { note = Note(words(e.code), false); waking = 0; return@launch }
                delay(5000)
                if (seen.status == Status.Online || waking == 0L) return@launch
                retry()
            }
            delay(60_000)
            if (seen.status != Status.Online && waking != 0L) {
                waking = 0
                note = Note("The PC did not wake up. Is Wake-on-LAN switched on in its BIOS and network card?", false)
            }
        }
    }

    // While a finger moves the slider only the newest value counts.
    private var wanted: Int? = null
    private var turning: Job? = null
    fun volume(level: Int) {
        wanted = level
        if (turning?.isActive == true) return
        turning = scope.launch {
            while (true) {
                val next = wanted ?: break
                wanted = null
                try { link?.core?.run(Command("volume.set", value = next)) } catch (e: LinkError) { note = Note("Volume: ${words(e.code)}", false); break }
            }
        }
    }

    private fun label(): String {
        val name = Settings.Global.getString(context.contentResolver, Settings.Global.DEVICE_NAME) ?: Build.MODEL ?: "Tablet"
        // Core takes up to 64 bytes.
        return name.filter { !it.isISOControl() }.trim().take(20).trim().ifEmpty { "Tablet" }.let { if (it.toByteArray().size > 64) "Tablet" else it }
    }

    suspend fun pairWith(address: String, code: String) = accept(pair(address, code, label()))

    private fun accept(next: Pairing) {
        forget()
        store.pairing = next; pairing = next
        show(visible)
    }

    /** Shows the question on the PC. When it already knows this tablet, the old pairing ends only after a yes. */
    fun askPc(address: String) {
        if (asking) return
        asking = true; refusal = null
        question = scope.launch {
            try { accept(ask(address, label()) { scope.launch { if (asking) asked = it } }) }
            catch (e: LinkError) {
                refusal = e
                if (pairing != null) note = Note(words(e.code), false)
            } finally { asked = null; asking = false }
        }
    }
    fun stopAsking() { question?.cancel() }

    fun forget() {
        following?.cancel(); following = null
        // The PC should not keep a device that nobody uses. If it is not there, it can be removed on the PC.
        link?.let { old -> scope.launch { runCatching { old.core.leave() }; old.close() } }
        link = null; icon = null; sleepy = false
        store.pairing = null; pairing = null
        seen = Seen(); games = null; scripts = emptyList(); waking = 0
    }
}
