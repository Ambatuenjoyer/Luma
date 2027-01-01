package luma.tablet

import androidx.compose.foundation.ExperimentalFoundationApi
import androidx.compose.foundation.background
import androidx.compose.foundation.basicMarquee
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlinx.coroutines.delay
import kotlinx.serialization.json.JsonElement
import luma.link.*
import java.time.LocalDateTime
import java.time.format.DateTimeFormatter

/** Set in tests, so that pictures do not depend on the time of day. */
val LocalNow = staticCompositionLocalOf<() -> Long> { System::currentTimeMillis }

@Composable
fun ticking(ms: Long): Long {
    val clock = LocalNow.current
    return produceState(clock(), ms) { while (true) { value = clock(); delay(ms - value % ms) } }.value
}

fun moment(ms: Long): LocalDateTime = LocalDateTime.ofInstant(java.time.Instant.ofEpochMilli(ms), java.time.ZoneId.systemDefault())
private val hours = DateTimeFormatter.ofPattern("HH:mm")
internal val date = DateTimeFormatter.ofPattern("EEEE, d MMMM", java.util.Locale.ENGLISH)

/** What the PC is, in one line, also when it is not there. */
fun condition(hub: Hub, now: Long): String = when (hub.seen.status) {
    Status.Online -> hub.seen.state["uptime"].long?.let { "On for ${time(it)}" } ?: "Connected"
    Status.Refused -> "This tablet was removed on the PC"
    Status.OtherPc -> "Another device answers at the PC's address"
    else -> if (hub.waking != 0L) "Waking up, ${(now - hub.waking).coerceAtLeast(0) / 1000} s" else if (hub.seen.status == Status.Connecting) "Connecting" else "Off, asleep or not in this network"
}

fun gameName(state: JsonElement?) = state["playing"]["title"].text ?: state["play"]["name"].text ?: state["game"].text?.removeSuffix(".exe")?.removeSuffix(".EXE")

@Composable
fun Home(hub: Hub, open: (Tab) -> Unit) = BoxWithConstraints(Modifier.fillMaxSize()) {
    val online = hub.seen.status == Status.Online
    if (maxWidth > maxHeight) Row(horizontalArrangement = Arrangement.spacedBy(16.dp)) {
        Column(Modifier.weight(1f).fillMaxHeight(), Arrangement.spacedBy(16.dp)) {
            Top(hub, open)
            Load(hub, Modifier.fillMaxWidth())
            Quick(hub, Modifier.fillMaxWidth().weight(1f), open)
        }
        Column(Modifier.weight(1f).fillMaxHeight(), Arrangement.spacedBy(16.dp)) {
            Playing(hub, Modifier.fillMaxWidth().weight(1f), open)
            Player(hub, Modifier.fillMaxWidth(), online)
        }
    } else Column(Modifier.verticalScroll(rememberScrollState()), Arrangement.spacedBy(16.dp)) {
        Top(hub, open)
        Playing(hub, Modifier.fillMaxWidth().height(340.dp), open)
        Player(hub, Modifier.fillMaxWidth(), online)
        Load(hub, Modifier.fillMaxWidth())
        Quick(hub, Modifier.fillMaxWidth().height(260.dp), open)
    }
}

@Composable
private fun Top(hub: Hub, open: (Tab) -> Unit) {
    val now = ticking(1000)
    Row(Modifier.fillMaxWidth().padding(horizontal = 6.dp), verticalAlignment = Alignment.CenterVertically) {
        Column(Modifier.weight(1f)) {
            Words(moment(now).format(hours), 64.sp)
            Words(moment(now).format(date), 16.sp, Soft)
        }
        val online = hub.seen.status == Status.Online
        Column(Modifier.weight(1f), horizontalAlignment = Alignment.End) {
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                Icon(if (online) "wifi" else "wifi-off", 18.dp, if (online) Good else Soft)
                Words(hub.pairing?.name ?: "PC", 17.sp)
            }
            Spacer(Modifier.height(4.dp))
            Words(condition(hub, now), 14.sp, Soft, lines = 2, align = androidx.compose.ui.text.style.TextAlign.End)
            if (hub.seen.status == Status.Offline || hub.seen.status == Status.Connecting && hub.seen.state == null) {
                Spacer(Modifier.height(10.dp))
                Push(if (hub.waking != 0L) "Waking up" else "Wake PC", icon = "power", strong = hub.waking == 0L, on = hub.waking == 0L) { hub.wakePc() }
            }
            if (hub.newer != null) Words("A newer Luma is out", 14.sp, Blue, Modifier.touch(label = "Update Luma", rest = Ground) { open(Tab.Settings) }.padding(8.dp, 6.dp))
            if (hub.seen.status == Status.Refused) {
                Spacer(Modifier.height(10.dp))
                Push("Connect again", icon = "plug-connected", strong = true, on = !hub.asking) { hub.pairing?.let { hub.askPc(it.address) } }
            }
        }
    }
}

@Composable
private fun Load(hub: Hub, modifier: Modifier) = Card(modifier) {
    // Old readings are not shown as if they were current.
    val h = hub.seen.state["hardware"].takeIf { hub.seen.status == Status.Online }
    val gpu = h["gpu"]
    fun share(used: JsonElement?, total: JsonElement?) = used.number?.let { u -> total.number?.takeIf { it > 0 }?.let { u / it * 100 } }
    fun degrees(v: JsonElement?) = v.number?.let { "${Math.round(it)}°C" }
    Row(Modifier.fillMaxWidth(), Arrangement.SpaceEvenly) {
        Ring("Processor", h["cpu"]["percent"].number, androidx.compose.ui.graphics.Color(0xFF35B1C9), degrees(h["cpu"]["temperature"]))
        Ring("Graphics", gpu["percent"].number, Blue, degrees(gpu["temperature"]))
        Ring("Memory", share(h["memory"]["used"], h["memory"]["total"]), Good, h["memory"]["used"].number?.let(::size))
        Ring("Video memory", share(gpu["memory_used"], gpu["memory_total"]), androidx.compose.ui.graphics.Color(0xFFB9A5E8), gpu["memory_used"].number?.let(::size))
    }
}

/** What Luma Server still knows while the PC is away, with the time it is from. */
@Composable
private fun ColumnScope.Before(past: Past) {
    val now = ticking(60_000)
    val state = past.state
    val then = moment(past.at)
    val day = then.toLocalDate().toEpochDay() - moment(now).toLocalDate().toEpochDay()
    Words("Last seen " + when (day) { 0L -> "today"; -1L -> "yesterday"; else -> then.format(date) } + ", " + then.format(hours), 22.sp, lines = 2)
    val name = gameName(state)
    val doing = name?.let { "Playing $it" } ?: state["front"]["title"].text?.let { "$it was in front" }
    if (doing != null) { Spacer(Modifier.height(4.dp)); Words(doing, 15.sp, Soft) }
    val week = past.reports["7"]
    // The days are those of the last contact. Only that same day is still today.
    val last = week["daily"].items.lastOrNull()
    if (last != null) {
        Spacer(Modifier.height(22.dp))
        Row(Modifier.fillMaxWidth()) {
            for ((label, seconds) in listOf((if (day == 0L) "Today" else "That day") to last["seconds"].long, "In games" to last["games"].long, "7 days" to week["daily"].items.sumOf { it["seconds"].long ?: 0 })) Column(Modifier.weight(1f)) {
                Words(label, 13.sp, Soft); Spacer(Modifier.height(2.dp)); Words(if (seconds == null || seconds == 0L) "–" else time(seconds), 20.sp)
            }
        }
    }
    val games = week["games"].items.sortedByDescending { it["last"].long ?: 0 }.take(4)
    if (games.isNotEmpty()) {
        Spacer(Modifier.height(24.dp)); Words("Played last", 13.sp, Soft); Spacer(Modifier.height(4.dp))
        for (g in games) Row(Modifier.fillMaxWidth().padding(vertical = 7.dp)) {
            Words(g["title"].text ?: "", 16.sp, modifier = Modifier.weight(1f)); Words(ago(now - (g["last"].long ?: now)), 14.sp, Soft)
        }
    }
}

@Composable
private fun Playing(hub: Hub, modifier: Modifier, open: (Tab) -> Unit) = Card(modifier, if (hub.seen.status != Status.Online && hub.past != null) "Before the PC went away" else "Playing now") {
    val state = hub.seen.state.takeIf { hub.seen.status == Status.Online }
    val name = gameName(state)
    val past = hub.past
    if (state == null && past != null) return@Card Before(past)
    if (name == null) {
        Column(Modifier.weight(1f).fillMaxWidth(), Arrangement.Center, Alignment.CenterHorizontally) {
            Icon("device-gamepad-2", 44.dp, Faint)
            Spacer(Modifier.height(14.dp))
            Words(if (state == null) "The PC is not connected" else "No game is running", 17.sp, Soft)
            if (state == null) { Spacer(Modifier.height(6.dp)); Words(if (hub.hasServer && hub.serverTrouble == null) "Asking Luma Server." else serverWords(hub), 14.sp, Soft, Modifier.widthIn(max = 420.dp), lines = 3, align = androidx.compose.ui.text.style.TextAlign.Center) }
            if (state != null) { Spacer(Modifier.height(18.dp)); Push("Choose a game", icon = "rocket") { open(Tab.Games) } }
        }
        return@Card
    }
    val play = state["play"]
    Words(name, 28.sp)
    val since = play["since"].long
    if (since != null) { Spacer(Modifier.height(4.dp)); Words(time((ticking(30_000) - hub.seen.skew - since).coerceAtLeast(0) / 1000), 15.sp, Soft) }
    Spacer(Modifier.height(18.dp))
    if (play["average"].number == null && play["fps"].number == null) {
        Words(when (state["modules"]["frames"].text) {
            null -> "This version of Luma on the PC does not measure frame rates yet."
            "denied" -> "The PC may not read frame rates yet. Open Activity there and press Allow."
            "starting", "ready" -> "Waiting for the first frame rates."
            else -> "The PC could not measure frame rates."
        }, 14.sp, Soft, lines = 3)
        return@Card
    }
    Row(Modifier.fillMaxWidth()) {
        for ((label, v, line) in listOf(Triple("Frame rate", play["fps"], Blue), Triple("Average", play["average"], null), Triple("1% low", play["low"], Orange))) Column(Modifier.weight(1f)) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                Words(label, 13.sp, Soft)
                // Which line in the chart below it is.
                if (line != null) Box(Modifier.padding(start = 7.dp).size(14.dp, 4.dp).background(line, androidx.compose.foundation.shape.RoundedCornerShape(2.dp)))
            }
            Spacer(Modifier.height(2.dp))
            Words(v.number?.let { "${Math.round(it)} fps" } ?: "–", 24.sp)
        }
    }
    Spacer(Modifier.height(16.dp))
    val recent = play["recent"].items
    if (recent.size > 1) Lines(listOf(Blue to recent.map { it["fps"].number }, Orange to recent.map { it["low"].number }), Modifier.fillMaxWidth().weight(1f))
}

@OptIn(ExperimentalFoundationApi::class)
@Composable
fun Player(hub: Hub, modifier: Modifier, online: Boolean) = Card(modifier) {
    val state = hub.seen.state.takeIf { online }
    val media = state["media"]
    val may = online && "media" in hub.scopes
    val playing = media["playing"].flag
    Row(verticalAlignment = Alignment.CenterVertically) {
        Column(Modifier.weight(1f)) {
            Words(media["title"].text ?: if (media != null) "Unknown title" else if (online) "Nothing is playing" else "Media player", 19.sp, if (media != null) Ink else Soft, Modifier.basicMarquee(iterations = 3))
            Spacer(Modifier.height(3.dp))
            Words(listOfNotNull(media["artist"].text, media["album"].text).joinToString(" · ").ifEmpty { " " }, 14.sp, Soft)
        }
        Round("player-skip-back", "Previous", on = may && media["can_previous"].flag) { hub.press(simple[2]) }
        Round(if (playing) "player-pause" else "player-play", if (playing) "Pause" else "Play", 64.dp, may, may) { hub.press(simple[0]) }
        Round("player-skip-forward", "Next", on = may && media["can_next"].flag) { hub.press(simple[1]) }
    }
    val length = media["duration_ms"].long
    val at = media["position_ms"].long
    if (length != null && at != null && length > 0) {
        val now = ticking(1000)
        // The PC tells the position only now and then. In between it moves on by itself.
        val position = (at + if (playing) (now - hub.seen.skew - (media["position_at"].long ?: now)).coerceAtLeast(0) else 0).coerceAtMost(length)
        Spacer(Modifier.height(12.dp))
        Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(12.dp)) {
            Words(clock(position), 13.sp, Soft)
            Bar(position.toFloat() / length, Ink, Modifier.weight(1f), 4.dp)
            Words(clock(length), 13.sp, Soft)
        }
    }
    Spacer(Modifier.height(8.dp))
    val volume = state["volume"]
    val loud = volume["level"].number
    val muted = volume["muted"].flag
    val can = online && loud != null && "audio" in hub.scopes
    Row(verticalAlignment = Alignment.CenterVertically) {
        Round(if (muted) "volume-3" else "volume", if (muted) "Unmute" else "Mute", 48.dp, can) { hub.press(simple[3]) }
        Slide(((loud ?: 0.0) / 100).toFloat(), "Volume", Modifier.weight(1f), can) { hub.volume(Math.round(it * 100)) }
        Words(loud?.let { "${it.toInt()}%" } ?: "–", 15.sp, if (muted) Faint else Soft, Modifier.width(52.dp), align = androidx.compose.ui.text.style.TextAlign.End)
    }
}

@Composable
private fun Quick(hub: Hub, modifier: Modifier, open: (Tab) -> Unit) = Card(modifier, "Stream deck") {
    val deck = hub.deck
    val keys = deck?.pages?.firstOrNull()?.keys.orEmpty().filterNotNull().take(8)
    if (keys.isEmpty()) {
        Words("Your first buttons appear here.", 15.sp, Soft)
        Spacer(Modifier.height(14.dp))
        Push("Open the deck", icon = "layout-grid") { open(Tab.Deck) }
        return@Card
    }
    for ((i, row) in keys.chunked(4).withIndex()) {
        if (i > 0) Spacer(Modifier.height(10.dp))
        Row(Modifier.fillMaxWidth().weight(1f), Arrangement.spacedBy(10.dp)) {
            for (key in row) DeckButton(hub, key, Modifier.weight(1f).fillMaxHeight(), small = true)
            repeat(4 - row.size) { Spacer(Modifier.weight(1f)) }
        }
    }
}
