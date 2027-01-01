package luma.tablet

import android.app.Application
import android.content.Context
import android.os.Build
import android.provider.Settings
import androidx.compose.runtime.*
import androidx.compose.ui.graphics.asImageBitmap
import kotlinx.coroutines.*
import kotlinx.coroutines.flow.collectLatest
import kotlinx.coroutines.flow.distinctUntilChanged
import kotlinx.coroutines.flow.first
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.JsonNull
import kotlinx.serialization.json.JsonObject
import luma.link.*

class App : Application() {
    val hub by lazy { Hub(this, Store(this)) }
}

/** A line at the bottom of the screen. [good] is something the PC confirmed. */
data class Note(val text: String, val good: Boolean)

/** The PC as Luma Server last heard of it. [state] and [reports] look like the PC's own, and are as old as [at]. */
data class Past(val at: Long, val canWake: Boolean, val state: JsonElement?, val reports: JsonElement?)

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
    // Without this many tablets drop what is sent to everybody, such as the PC's call that it is awake.
    private val calls by lazy {
        runCatching { (context.getSystemService(Context.WIFI_SERVICE) as android.net.wifi.WifiManager).createMulticastLock("luma").apply { setReferenceCounted(false) } }.getOrNull()
    }

    internal var server: Server? = store.pass?.let(::Server); private set
    internal val core get() = link?.core
    val lights = Lights(this, scope)
    val assistant = Assistant(this, scope)
    var hasServer by mutableStateOf(server != null); private set
    var past by mutableStateOf<Past?>(null)
    /** Why the tablet has no access to the server, or got nothing from it. Null while all is well. */
    var serverTrouble by mutableStateOf<String?>(null)
    /** The number of a newer build of this app, once there is one. */
    var newer by mutableStateOf<Int?>(null)
    internal fun hasServerForTest() { hasServer = true }

    val scopes get() = pairing?.scopes.orEmpty()
    val covers = Covers(context) { path ->
        try { link?.core?.get(path)["jpg"].text?.let(::picture) } catch (e: LinkError) { if (e.status == 404) ByteArray(0) else null }
    }
    val desktop = Desktop(context, store)
    init { scope.launch { desktop.open() } }
    /** What the PC reports, null while it is away. */
    val live get() = seen.state.takeIf { seen.status == Status.Online || seen.status == Status.Connecting }
    private fun picture(text: String) = android.util.Base64.decode(text, android.util.Base64.DEFAULT)

    /** Fetches the desktop's picture whenever it is another one than the copy here. */
    private suspend fun wallpaper() = snapshotFlow { (seen.state as? JsonObject).takeIf { seen.status == Status.Online }?.let { all -> all.getOrElse("wallpaper") { null } } }.collect { now ->
        // A PC with an older Luma says nothing about it. Null is a desktop without a picture.
        if (now is JsonNull && seen.state["modules"]["agent"].text == "ready") desktop.drop()
        val id = now.text ?: return@collect
        if (id == store.desktop) return@collect
        runCatching {
            val reply = link?.core?.get("wallpaper")
            desktop.keep(reply["id"].text ?: return@runCatching, picture(reply["jpg"].text ?: return@runCatching))
        }.onFailure { if (it is CancellationException) throw it }
    }

    /** A deck that another tablet, or this one before it was set up anew, has left on the server, and since when it is there. */
    var kept by mutableStateOf<Pair<Long, Deck>?>(null)
    private var copying: Job? = null

    fun save(next: Deck) {
        deck = next; store.deck = next
        copying?.cancel(); copying = scope.launch { delay(5_000); runCatching { mirror() } }
    }
    /** What the server knows about Unraid and services, null when neither is set up there. */
    var house by mutableStateOf<JsonElement?>(null)
    var houseLost by mutableStateOf(false); private set
    suspend fun look() {
        val on = server ?: return
        try {
            val seen = on.house()
            house = seen.takeIf { it["services"].items.isNotEmpty() || it["unraid"] != null }
            houseLost = false
        } catch (e: LinkError) { if (e.status == 404) house = null else houseLost = true }
    }
    private var heard by mutableLongStateOf(store.heard)
    /** What is unusual on the PC right now and has not been put away. */
    val alerts get() = if (!options.alerts || seen.status != Status.Online) emptyList()
        else seen.state["activity"]["unusual"].items.filter { it["open"].flag && (it["id"].long ?: 0) > heard }
    fun putAway() { heard = maxOf(heard, seen.state["activity"]["unusual"].items.maxOfOrNull { it["id"].long ?: 0 } ?: 0); store.heard = heard }

    // ---- Luma Server managing this tablet, see Managed.kt
    var managed by mutableStateOf(store.managed); private set
    /** Whether the server has a connection right now. */
    var reached by mutableStateOf(false)
    /** The steps in Android's settings are on the screen. */
    var inviting by mutableStateOf(false)
    var trying by mutableStateOf(false); private set

    private fun managed(on: Boolean) { managed = on; store.managed = on; if (!on) reached = false }

    private suspend fun report(code: String? = null) {
        val on = server ?: throw LinkError("no_server")
        val (door, pair) = coroutineScope {
            val pair = code?.let { async { context.door(PAIRING_DOOR, 6_000) } }
            context.door(DOOR, if (code == null) 12_000 else 6_000) to pair?.await()
        }
        if (door == null || code != null && pair == null) throw LinkError("no_door")
        on.manage(door, pair?.let { it to code!! }, withContext(Dispatchers.IO) { context.appNames() })
        managed(true); reached = true; inviting = false
    }

    /** A server that was allowed in before needs no code. Everything else needs somebody at Android's settings. */
    fun manage() {
        if (trying) return
        trying = true
        scope.launch {
            try {
                (server ?: throw LinkError("no_server")).managed()
                if (context.debugging(true)) report() else inviting = true
            } catch (e: LinkError) {
                if (e.code in setOf("no_door", "not_paired")) inviting = true
                else note = Note(words(if (e.status == 404) "server_too_old" else if (e.code == "unreachable") "server_unreachable" else e.code), false)
            } finally { trying = false }
        }
    }

    fun typed(code: String): Job = scope.launch {
        if (code.length != 6) return@launch context.askForCode("That were not six digits. Type them here.")
        try { report(code); context.sayManaged("Manages this tablet now.") }
        catch (e: LinkError) { context.askForCode(words(if (e.code == "unreachable") "server_unreachable" else e.code)) }
    }

    /** Makes the connection again if it is gone. False when that has to be tried later. */
    suspend fun comeBack(): Boolean {
        val on = server ?: return false
        try {
            val now = on.managed()
            // Ended on the PC.
            if (!now["managed"].flag) { managed(false); return true }
            reached = now["online"].flag
            if (!reached) { context.debugging(true); report() }
        } catch (e: LinkError) { reached = false }
        return reached
    }

    fun unmanage() {
        val on = server
        managed(false)
        scope.launch { runCatching { on?.unmanage() }; context.debugging(false) }
    }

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
            launch { away() }
            launch { wallpaper() }
            launch { while (true) { if (managed) comeBack(); delay(60_000) } }
            launch { snapshotFlow { hasServer }.collect { if (it) look() } }
            launch { while (true) { newer = newerBuild() ?: newer; delay(6 * 3_600_000L) } }
            // Also when the PC gets its server while the tablet is already connected.
            launch {
                snapshotFlow { if (seen.status == Status.Online) seen.state["server"].let { it["pin"].text to it["address"].text } else null }
                    .distinctUntilChanged().collectLatest { if (it != null) settle(it.first) }
            }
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
        scope.launch { lights.load() }
    }

    /** Tries until this tablet has its access. One attempt is not enough: the PC may have woken up before its network did. */
    private suspend fun settle(pin: String?) {
        // Core says so for a moment after its start as well.
        if (pin == null) { delay(60_000); serverTrouble = null; return take(null) }
        var pause = 5_000L
        while (true) {
            try {
                meet()
                serverTrouble = null
                withTimeoutOrNull(30_000) { snapshotFlow { deck != null }.first { it } }
                return mirror()
            } catch (e: LinkError) {
                // The server was made anew, or the access was ended there. The next round asks the PC for another one.
                if (e.status == 401 && seen.status == Status.Online) take(null)
                serverTrouble = if (e.code == "unreachable") "server_unreachable" else e.code
            }
            delay(pause)
            pause = (pause * 2).coerceAtMost(300_000)
        }
    }

    private fun take(pass: Pass?) {
        if (pass?.token == server?.pass?.token && pass?.address == server?.pass?.address) return
        server?.close()
        server = pass?.let(::Server)
        store.pass = pass
        hasServer = pass != null
        if (pass == null) { past = null; kept = null; house = null; lights.clear() }
    }

    /** Keeps the access to the server the PC is connected to. */
    private suspend fun meet() {
        val core = link?.core ?: return
        val theirs = seen.state["server"]
        val pin = theirs["pin"].text ?: return
        val own = server?.pass
        if (own?.pin != pin) take(core.pass())
        else theirs["address"].text?.let { take(own.copy(address = it)) }
    }

    /** Leaves a copy of the deck with the server when it is a new one, and sees what else is there. */
    private suspend fun mirror() {
        val on = server ?: return
        val mine = deck?.write()?.let(Json::parseToJsonElement) ?: return
        val all = on.decks().items
        if (all.firstOrNull { it["own"].flag }?.get("deck") != mine) on.keep(mine.jsonObject)
        kept = all.firstOrNull { !it["own"].flag && it["deck"] != mine }?.let { d -> runCatching { (d["at"].long ?: 0) to Deck.read(d["deck"].toString()) }.getOrNull() }
    }

    /** While the PC is away the server tells what it looked like. It is asked rarely, because nothing changes there. */
    private suspend fun away() {
        while (true) {
            snapshotFlow { seen.status == Status.Offline && hasServer }.first { it }
            try {
                val last = server?.last()
                past = Past(last["at"].long ?: 0, last["can_wake"].flag, last["body"]["state"], last["body"]["reports"])
                serverTrouble = null
            } catch (e: LinkError) {
                serverTrouble = if (e.code == "unreachable") "server_unreachable" else e.code
                // Removed on the PC, or the server was made anew. The PC gives a new access when it is back.
                if (e.status == 401) take(null)
            }
            withTimeoutOrNull(60_000) { snapshotFlow { seen.status == Status.Offline && hasServer }.first { !it } }
        }
    }

    suspend fun history(days: Int): JsonElement = try {
        (server ?: throw LinkError("no_server")).history(days, java.time.LocalDate.now().toEpochDay())
    } catch (e: LinkError) { throw if (e.code == "unreachable") LinkError("server_unreachable") else e }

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

    /** From the PC, or while it is away from the server as it was then. */
    suspend fun report(days: Int, game: String?): JsonElement =
        if (seen.status != Status.Online) past?.reports?.get("$days") ?: throw LinkError("unreachable") else
        (link ?: throw LinkError("unreachable")).core.get("activity/report?days=$days" + (game?.let { "&game=" + android.net.Uri.encode(it) } ?: ""))

    /** A week and what happened, or null from a PC whose Core is too old for it. Away, the server has the last two weeks and the latest entries. */
    suspend fun recap(week: Int): JsonElement? = if (seen.status != Status.Online) past?.reports?.get("week$week") else fromCore("activity/recap?week=$week")
    suspend fun timeline(kind: String?, search: String): List<JsonElement>? = if (seen.status != Status.Online) past?.reports?.get("timeline")?.items?.filter { it["title"].text.orEmpty().contains(search, true) }
        else fromCore("activity/timeline?limit=150" + (kind?.let { "&kind=$it" } ?: "") + if (search.isEmpty()) "" else "&search=" + android.net.Uri.encode(search))?.items
    private suspend fun fromCore(path: String): JsonElement? = try { (link ?: throw LinkError("unreachable")).core.get(path) } catch (e: LinkError) { if (e.status == 404) null else throw e }

    fun retry() { link?.retry() }
    fun touched() { link?.touched() }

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
            var helped = false
            // The first packets can be lost while the network itself wakes up.
            repeat(6) {
                // From two places: this Wi-Fi may keep such packets to itself, the server is wired as a rule.
                server?.let { launch { runCatching { it.wake(); helped = true } } }
                try { wake(mac, pair.broadcast) } catch (e: LinkError) { if (past?.canWake != true) { note = Note(words(e.code), false); waking = 0; return@launch } }
                delay(5000)
                if (seen.status == Status.Online || waking == 0L) return@launch
                retry()
            }
            delay(60_000)
            if (seen.status != Status.Online && waking != 0L) {
                waking = 0
                note = Note((if (helped) "The tablet and Luma Server both called the PC" else "The tablet called the PC") + ", but it did not wake up. Is Wake-on-LAN switched on in its BIOS and network card?", false)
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
        if (managed) { managed(false); context.debugging(false) }
        inviting = false
        server?.let { old -> scope.launch { runCatching { old.leave() }; old.close() } }
        server = null; store.pass = null; hasServer = false; past = null; serverTrouble = null
        link = null; desktop.drop(); sleepy = false; lights.clear(); assistant.forget()
        store.pairing = null; pairing = null
        seen = Seen(); games = null; scripts = emptyList(); waking = 0
    }
}
