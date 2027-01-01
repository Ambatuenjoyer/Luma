package luma.tablet

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicText
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalFocusManager
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.input.KeyboardCapitalization
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.buildJsonObject
import kotlinx.serialization.json.put
import luma.link.*

/** Luma AI: the model on the PC writes one command for a request. Here it is asked, shown and allowed. Nothing runs on the tablet. */
class Assistant(private val hub: Hub, private val scope: CoroutineScope) {
    enum class Stage { Idle, Thinking, Review, Running, Done, Failed }

    var text by mutableStateOf("")
    var stage by mutableStateOf(Stage.Idle); private set
    /** What the PC said about the command, and then about its result. */
    var found by mutableStateOf<JsonElement?>(null); private set
    var result by mutableStateOf<JsonElement?>(null); private set
    var trouble by mutableStateOf<String?>(null); private set
    /** Whether the PC has its model. */
    var ready by mutableStateOf<JsonElement?>(null); internal set
    private var work: Job? = null
    private var since = 0L

    val allowed get() = "assistant" in hub.scopes
    val busy get() = stage == Stage.Thinking || stage == Stage.Running

    suspend fun look() { if (allowed) try { ready = hub.core?.get("assistant") ?: return } catch (e: LinkError) { if (e.code != "unreachable") trouble = words(e.code) } }

    fun ask() {
        val core = hub.core ?: return
        val request = text.trim().take(1000)
        if (busy || request.isEmpty()) return
        stage = Stage.Thinking; found = null; result = null; trouble = null
        work = scope.launch {
            try {
                // Seconds as a rule. Without a graphics card it takes minutes.
                val reply = core.post("assistant/ask", buildJsonObject { put("text", request) }, 700)
                take(reply)
                if (stage == Stage.Running) finish(core, false)
            } catch (e: LinkError) { fail(if (e.code == "unreachable") "ai_unreachable" else e.code); look() }
        }
    }

    /** What the model wrote. Only a command that reads goes on by itself, and the PC checks that again. */
    internal fun take(reply: JsonElement) {
        found = reply; since = System.nanoTime()
        stage = when {
            reply["command"].text.isNullOrEmpty() -> { trouble = reply["error"].text?.let(::words) ?: "No command fits. Try other words."; Stage.Failed }
            reply["safe"].flag -> Stage.Running
            else -> Stage.Review
        }
    }
    internal fun show(done: JsonElement) { result = done; stage = Stage.Done }

    /** Somebody has read the command and said yes. */
    fun run() {
        val core = hub.core ?: return
        // A touch that was meant for something else must not land here.
        if (stage != Stage.Review || System.nanoTime() - since < 500_000_000) return
        stage = Stage.Running
        work = scope.launch { try { finish(core, true) } catch (e: LinkError) { fail(e.code) } }
    }

    private suspend fun finish(core: Core, confirmed: Boolean) =
        show(core.post("assistant/run", buildJsonObject { put("command", found["command"].text); put("confirmed", confirmed) }, 660))

    private fun fail(code: String) { trouble = words(code); stage = Stage.Failed }

    /** A change that runs cannot be called back, so only the question can be dropped. */
    fun clear() {
        if (stage == Stage.Running) return
        work?.cancel(); work = null
        stage = Stage.Idle; found = null; result = null; trouble = null
    }
    internal fun forget() { work?.cancel(); work = null; stage = Stage.Idle; found = null; result = null; trouble = null; ready = null; text = "" }
}

private val examples = listOf("Find PDFs from last month over 10 MB", "How much space is free on C", "Add milk to my shopping list on the desktop", "Delete the screenshots on my desktop", "Which programs use the most memory")

@Composable
fun AssistantScreen(hub: Hub) {
    val ai = hub.assistant
    val online = hub.seen.status == Status.Online
    val focus = LocalFocusManager.current
    if (!ai.allowed) return Empty("sparkles", "Luma AI runs commands on your PC", "The PC has to allow that once. If this page stays, Luma on the PC needs an update first.") {
        Push("Ask the PC", icon = "plug-connected", strong = online, on = online && !hub.asking) { hub.pairing?.let { hub.askPc(it.address) } }
    }
    LaunchedEffect(online) { while (online) { ai.look(); delay(5_000) } }
    fun go() { focus.clearFocus(); ai.ask() }
    Column(Modifier.fillMaxSize(), Arrangement.spacedBy(16.dp)) {
        Row(Modifier.fillMaxWidth(), Arrangement.spacedBy(10.dp), Alignment.CenterVertically) {
            Field(ai.text, "What should Luma AI do on your PC?", Modifier.weight(1f), KeyboardOptions(KeyboardCapitalization.Sentences, imeAction = ImeAction.Go), ::go) { if (!ai.busy) ai.text = it.take(1000) }
            val can = online && !ai.busy && ai.text.isNotBlank() && ai.ready?.get("installed").flag
            Push("Ask", icon = "sparkles", strong = true, on = can, act = ::go)
        }
        when {
            !online -> Empty("wifi-off", "The PC is away", "The model runs on the PC, so it has to be on.")
            ai.stage == Assistant.Stage.Idle -> Idle(ai)
            else -> Answer(ai)
        }
    }
}

@Composable
private fun Empty(icon: String, title: String, text: String, more: @Composable () -> Unit = {}) =
    Column(Modifier.fillMaxSize(), Arrangement.Center, Alignment.CenterHorizontally) {
        Icon(icon, 44.dp, Faint); Spacer(Modifier.height(16.dp)); Words(title, 20.sp); Spacer(Modifier.height(8.dp))
        Words(text, 15.sp, Soft, Modifier.widthIn(max = 560.dp), lines = 3, align = androidx.compose.ui.text.style.TextAlign.Center); Spacer(Modifier.height(20.dp)); more()
    }

@Composable
private fun Idle(ai: Assistant) {
    val now = ai.ready
    val game = now["game"].text
    when {
        now == null -> ai.trouble?.let { Empty("alert-triangle", "That did not work", it) }
        now["downloading"].flag -> {
            val all = now["size"].number ?: 0.0; val have = now["have"].number ?: 0.0
            Empty("sparkles", "The PC is downloading the model", "${size(have)} of ${size(all)}") { Bar(if (all > 0) (have / all).toFloat() else 0f, Blue, Modifier.width(360.dp)) }
        }
        !now["installed"].flag -> Empty("sparkles", "Luma AI is not set up yet", "On the PC, click its icon in the top bar and ask something. It offers the model, one download of 7.5 GB.")
        game != null -> Empty("device-gamepad-2", "Off while a game runs", "The model would take graphics memory from it.")
        else -> Card(Modifier.fillMaxWidth(), "For example") {
            for (e in examples) Words(e, 17.sp, modifier = Modifier.fillMaxWidth().touch(label = e) { ai.text = e }.padding(12.dp, 14.dp))
            Spacer(Modifier.height(8.dp))
            Words("What only looks things up runs at once. Changes show their command first and wait for you. It gets things wrong at times, so read it.", 14.sp, Soft, Modifier.padding(horizontal = 12.dp), lines = 3)
        }
    }
}

@Composable
private fun Code(text: String, modifier: Modifier = Modifier) =
    BasicText(text, modifier.fillMaxWidth().background(Raised, RoundedCornerShape(12.dp)).padding(16.dp, 14.dp), style = TextStyle(Ink, 15.sp, fontFamily = FontFamily.Monospace))

@Composable
private fun Answer(ai: Assistant) = Card(Modifier.fillMaxSize()) {
    val found = ai.found; val done = ai.result; val stage = ai.stage
    val files = done["files"].items
    found["note"].text?.takeIf { it.isNotEmpty() }?.let { Words(it, 18.sp, lines = 4); Spacer(Modifier.height(14.dp)) }
    // All of it, however long: nobody should say yes to something that is cut off.
    val command = found["command"].text?.takeIf { it.isNotEmpty() }
    if (stage == Assistant.Stage.Review) Box(Modifier.weight(1f).fillMaxWidth().verticalScroll(rememberScrollState())) { Code(command.orEmpty()) }
    else if (command != null) Box(Modifier.heightIn(max = 130.dp).verticalScroll(rememberScrollState())) { Code(command) }
    Spacer(Modifier.height(16.dp))
    when (stage) {
        Assistant.Stage.Thinking -> Working("Writing a command. The first one after a break has to load the model.")
        Assistant.Stage.Running -> Working(if (found["safe"].flag) "Running. This one only reads." else "Running")
        Assistant.Stage.Review -> Row(verticalAlignment = Alignment.CenterVertically) {
            val site = found["opens"].text.orEmpty()
            if (site.isNotEmpty()) Words("Opens $site in the PC's browser. Your words go there.", 15.sp, Soft, Modifier.weight(1f), lines = 2)
            else if (found["undo"].flag) Words("Deleted files go to the Recycle Bin, overwritten ones are kept.", 15.sp, Soft, Modifier.weight(1f), lines = 2)
            else {
                Icon("alert-triangle", 22.dp, Orange); Spacer(Modifier.width(12.dp))
                Words("Luma cannot undo this: " + found["unsure"].items.mapNotNull { it.text }.joinToString(), 15.sp, modifier = Modifier.weight(1f), lines = 3)
            }
            Spacer(Modifier.width(16.dp))
            Push("Cancel") { ai.clear() }; Spacer(Modifier.width(10.dp)); Push("Run", icon = "player-play", strong = true) { ai.run() }
        }
        Assistant.Stage.Failed -> Words(ai.trouble.orEmpty(), 16.sp, Bad, lines = 4)
        Assistant.Stage.Done -> {
            Words(outcome(done, found["safe"].flag), 15.sp, Soft, lines = 2)
            done["errors"].items.firstOrNull()?.text?.takeIf { !found["safe"].flag || files.isEmpty() && done["text"].text.isNullOrEmpty() }?.let { Words(it, 15.sp, Orange, Modifier.padding(top = 8.dp), lines = 3) }
            Spacer(Modifier.height(10.dp))
            LazyColumn(Modifier.weight(1f).fillMaxWidth()) {
                items(files) { f ->
                    val path = f["path"].text.orEmpty(); val bytes = f["size"].number ?: -1.0
                    Row(Modifier.fillMaxWidth().padding(vertical = 9.dp), Arrangement.spacedBy(14.dp), Alignment.CenterVertically) {
                        Icon(if (bytes < 0) "folder" else "file", 22.dp, Soft)
                        Column(Modifier.weight(1f)) { Words(f["name"].text.orEmpty(), 16.sp); Words(path.substringBeforeLast('\\'), 13.sp, Soft) }
                        Column(horizontalAlignment = Alignment.End) { if (bytes >= 0) Words(small(bytes), 14.sp, Soft); Words(f["at"].text.orEmpty(), 13.sp, Faint) }
                    }
                }
                done["text"].text?.takeIf { it.isNotEmpty() }?.let { item { Code(it) } }
            }
        }
        else -> {}
    }
    if (stage == Assistant.Stage.Failed || stage == Assistant.Stage.Done) { Spacer(Modifier.height(14.dp)); Push("Ask something else") { ai.clear(); ai.text = "" } }
    if (stage == Assistant.Stage.Thinking) { Spacer(Modifier.height(14.dp)); Push("Cancel") { ai.clear() } }
}

@Composable
private fun Working(text: String) = Row(verticalAlignment = Alignment.CenterVertically) { Icon("sparkles", 22.dp, Blue); Spacer(Modifier.width(12.dp)); Words(text, 16.sp, Soft, lines = 2) }

/** One line on what came out of it. */
internal fun outcome(done: JsonElement?, safe: Boolean): String {
    val count = done["count"].long ?: 0; val deleted = done["deleted"].long ?: 0; val kept = done["kept"].long ?: 0
    return listOfNotNull(
        if (count > 0) "$count result" + (if (count == 1L) "" else "s") + (if (count > 100) ", the first 100 shown" else "")
        else if (!done["text"].text.isNullOrEmpty()) null else if (safe) "Nothing found" else if (done["errors"].items.isNotEmpty()) "Not everything worked" else "Done",
        if (deleted > 0) "$deleted in the Recycle Bin" else null,
        if (kept > 0) "$kept overwritten, the old ${if (kept == 1L) "file is" else "files are"} kept on the PC for 30 days" else null).joinToString(". ").let { if (it.isEmpty()) it else "$it." }
}

private fun small(bytes: Double) = if (bytes < 1 shl 20) "${Math.ceil(bytes / 1024).toInt()} KB" else size(bytes)
