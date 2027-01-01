package luma.tablet

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlinx.coroutines.delay
import kotlinx.serialization.json.JsonElement
import luma.link.*

private enum class View(val title: String) { Now("Now"), Apps("Apps"), Games("Games"), History("History"), Timeline("Timeline") }

/** The desktop's Activity panel, read from the same report. */
@Composable
fun ActivityScreen(hub: Hub, sample: JsonElement? = null, start: Int = 0) = Column(Modifier.fillMaxSize(), Arrangement.spacedBy(16.dp)) {
    var view by remember { mutableStateOf(View.entries[start]) }
    var days by remember { mutableIntStateOf(7) }
    var game by remember { mutableStateOf<String?>(null) }
    var report by remember { mutableStateOf(sample) }
    var problem by remember { mutableStateOf<String?>(null) }
    var span by remember { mutableIntStateOf(30) }
    val online = hub.seen.status == Status.Online
    val past = hub.past
    if (sample == null && view != View.Timeline && view != View.History) LaunchedEffect(days, game, online, view == View.Now, past) {
        // Away, the server has the PC's last answers. They do not change, so one look is enough.
        if (!online && past != null) { report = past.reports["$days"]; problem = null }
        while (online) {
            try { report = hub.report(days, game); problem = null }
            catch (e: LinkError) {
                problem = if (e.status == 404) "Luma on this PC does not record activity yet. It comes with a later version." else words(e.code)
                if (e.status == 404) break
            }
            // What runs right now is measured every three seconds, the rest changes by the minute.
            delay(if (view == View.Now) 3000 else 30_000)
        }
    }
    Row(Modifier.fillMaxWidth(), Arrangement.spacedBy(8.dp), Alignment.CenterVertically) {
        Words("Activity", 22.sp, modifier = Modifier.padding(horizontal = 6.dp))
        Choice(View.entries.filter { it != View.History || hub.hasServer || sample != null }.map { it to it.title }, view, Modifier.weight(1f)) { view = it }
        if (view == View.History) Choice(listOf(30 to "30 days", 90 to "90 days", 365 to "Year"), span) { span = it }
        else if (view == View.Apps || view == View.Games) Choice(listOf(1 to if (online || past == null) "Today" else "1 day", 7 to "7 days", 30 to "30 days"), days) { days = it }
    }
    if (view == View.History) return@Column History(hub, span, sample)
    if (!online && past != null) Words("The PC is away. This is from ${moment(past.at).format(java.time.format.DateTimeFormatter.ofPattern("d MMMM, HH:mm", java.util.Locale.ENGLISH))}.", 14.sp, Soft, Modifier.padding(horizontal = 6.dp))
    if (view == View.Timeline) return@Column Timeline(hub, sample)
    val r = report
    when {
        problem != null -> Words(problem!!, 16.sp, Soft, Modifier.padding(6.dp), lines = 3)
        r == null -> Words(if (online) "Reading" else "The PC is not connected. " + if (hub.hasServer && hub.serverTrouble == null) "Asking Luma Server." else serverWords(hub), 16.sp, Soft, Modifier.padding(6.dp), lines = 3)
        view == View.Now -> Now(r, online)
        view == View.Apps -> Apps(r, days)
        else -> Games(r) { game = it }
    }
}

@Composable
private fun Cells(vararg texts: String, first: Float = 2.4f, color: Color = Ink, size: Int = 15) = Row(Modifier.fillMaxWidth().padding(horizontal = 8.dp, vertical = 9.dp), Arrangement.spacedBy(10.dp)) {
    texts.forEachIndexed { i, text -> Words(text, size.sp, if (i == 0 || color != Ink) color else Soft, Modifier.weight(if (i == 0) first else 1f), align = if (i == 0) TextAlign.Start else TextAlign.End) }
}

private fun percent(v: JsonElement?) = v.number?.let { "${Math.round(it)}%" } ?: "–"
private fun bytes(v: JsonElement?) = v.number?.let(::size) ?: "–"
private fun whole(v: JsonElement?) = v.number?.let { "${Math.round(it)}" } ?: "–"

@Composable
private fun Now(r: JsonElement, online: Boolean) = Row(Modifier.fillMaxSize(), Arrangement.spacedBy(16.dp)) {
    Card(Modifier.weight(1.6f).fillMaxHeight(), if (online) "Running now" else "Running when the PC was last seen", 16.dp) {
        Cells("App", "Processor", "Graphics", "Memory", color = Soft, size = 13)
        Column(Modifier.verticalScroll(rememberScrollState())) {
            for (a in r["now"]["apps"].items) Cells(a["title"].text ?: "", percent(a["cpu"]), percent(a["gpu"]), bytes(a["memory"]))
        }
    }
    Card(Modifier.weight(1f).fillMaxHeight(), "Unusual", 16.dp) {
        val all = r["unusual"].items
        val now = LocalNow.current()
        if (all.isEmpty()) Words("Nothing stands out. Luma compares each app with its own past, which takes a few days.", 15.sp, Soft, Modifier.padding(4.dp), lines = 4)
        Column(Modifier.verticalScroll(rememberScrollState())) {
            for (u in all) Row(Modifier.fillMaxWidth().padding(vertical = 9.dp), Arrangement.spacedBy(12.dp)) {
                Icon("alert-triangle", 20.dp, if (u["open"].flag) Orange else Faint)
                Column {
                    Words(u["title"].text ?: "", 15.sp)
                    Words(u["text"].text ?: "", 14.sp, Soft, lines = 3)
                    Words(if (u["open"].flag) (if (online) "Now" else "Then") else ago(now - (u["until"].long ?: now)), 13.sp, Faint)
                }
            }
        }
    }
}

@Composable
private fun Apps(r: JsonElement, days: Int) = Row(Modifier.fillMaxSize(), Arrangement.spacedBy(16.dp)) {
    val apps = r["apps"].items
    val most = apps.maxOfOrNull { it["seconds"].number ?: 0.0 } ?: 0.0
    Card(Modifier.weight(1.4f).fillMaxHeight(), "Active time", 16.dp) {
        if (apps.isEmpty()) Words("Nothing recorded in this time.", 15.sp, Soft, Modifier.padding(4.dp))
        Column(Modifier.verticalScroll(rememberScrollState())) {
            for (a in apps) Column(Modifier.fillMaxWidth().padding(8.dp)) {
                Row {
                    Words(a["title"].text ?: "", 15.sp, modifier = Modifier.weight(1f))
                    Words(time(a["seconds"].long ?: 0) + (a["visible"].long?.let { ", ${time(it)} on screen" } ?: ""), 15.sp, Soft)
                }
                Spacer(Modifier.height(7.dp))
                Bar(((a["seconds"].number ?: 0.0) / most).toFloat(), if (a["game"].flag) Orange else Blue, Modifier.fillMaxWidth())
            }
        }
    }
    val daily = r["daily"].items
    Card(Modifier.weight(1f).fillMaxHeight(), if (days == 1) "One day" else "Per day", 20.dp) {
        val total = daily.sumOf { it["seconds"].long ?: 0 }
        Words(time(total), 28.sp)
        Words("${time(daily.sumOf { it["games"].long ?: 0 })} of it in games", 14.sp, Soft)
        Spacer(Modifier.height(18.dp))
        Columns(daily)
        if (daily.size in 2..10) {
            Spacer(Modifier.height(8.dp))
            Under(daily) { it.dayOfWeek.getDisplayName(java.time.format.TextStyle.SHORT, java.util.Locale.ENGLISH) }
        }
        Spacer(Modifier.height(14.dp))
        Legend("Games" to Orange, "Everything else" to Blue)
    }
}

@Composable
private fun Under(bars: List<JsonElement>, name: (java.time.LocalDate) -> String) = Row(Modifier.fillMaxWidth(), Arrangement.spacedBy(10.dp)) {
    for (d in bars) Words(runCatching { name(java.time.LocalDate.parse(d["day"].text)) }.getOrDefault(""), 12.sp, Soft, Modifier.weight(1f), align = TextAlign.Center)
}

@Composable
private fun ColumnScope.Columns(daily: List<JsonElement>) {
        val high = daily.maxOfOrNull { it["seconds"].number ?: 0.0 }?.coerceAtLeast(1.0) ?: 1.0
        Row(Modifier.weight(1f).fillMaxWidth(), Arrangement.spacedBy(if (daily.size > 10) 3.dp else 10.dp), Alignment.Bottom) {
            for (d in daily) {
                val all = ((d["seconds"].number ?: 0.0) / high).toFloat(); val games = ((d["games"].number ?: 0.0) / high).toFloat()
                Column(Modifier.weight(1f).fillMaxHeight(), Arrangement.Bottom) {
                    val top = RoundedCornerShape(topStart = 4.dp, topEnd = 4.dp)
                    if (1 - all > 0.001f) Spacer(Modifier.weight(1 - all))
                    if (all - games > 0.001f) Box(Modifier.fillMaxWidth().weight(all - games).background(Blue, top))
                    if (games > 0.001f) Box(Modifier.fillMaxWidth().padding(top = 2.dp).weight(games).background(Orange, if (all - games > 0.001f) RoundedCornerShape(0.dp) else top))
                }
            }
        }
}

private val Kinds = listOf(null to "All", "games" to "Games", "updates" to "Updates", "crashes" to "Crashes", "unusual" to "Unusual")

/** One week in short, and beside it everything that happened on the PC. */
@Composable
private fun Timeline(hub: Hub, sample: JsonElement?) {
    val online = hub.seen.status == Status.Online
    var week by remember { mutableIntStateOf(1) }
    var kind by remember { mutableStateOf<String?>(null) }
    var search by remember { mutableStateOf("") }
    var recap by remember { mutableStateOf(sample["recap"]) }
    var events by remember { mutableStateOf(sample["timeline"]?.items) }
    var problem by remember { mutableStateOf<String?>(null) }
    if (sample == null) LaunchedEffect(week, kind, search, online, hub.past) {
        if (search.isNotEmpty()) delay(300)
        while (true) {
            problem = try {
                recap = hub.recap(week); events = hub.timeline(kind, search)
                if (recap == null || events == null) if (online) "This comes with a later version of Luma on the PC." else "The PC is not connected." else null
            } catch (e: LinkError) { words(e.code) }
            if (!online) break
            delay(60_000)
        }
    }
    val r = recap; val all = events
    if (r == null || all == null) return Words(problem ?: "Reading", 16.sp, Soft, Modifier.padding(6.dp))
    Row(Modifier.fillMaxSize(), Arrangement.spacedBy(16.dp)) {
        Card(Modifier.weight(1f).fillMaxHeight(), pad = 16.dp) {
            Choice(listOf(1 to "Last week", 0 to "This week"), week) { week = it }
            Spacer(Modifier.height(10.dp))
            val total = r["seconds"].long ?: 0; val before = r["before"]["seconds"].number
            Words(time(total), 28.sp, modifier = Modifier.padding(horizontal = 4.dp))
            Words("${time(r["games_seconds"].long ?: 0)} of it in games" + if (before != null && before > 0) Math.round((total / before - 1) * 100).let { ", ${if (it > 0) "+" else if (it < 0) "−" else ""}${kotlin.math.abs(it)}% on the week before" } else "",
                14.sp, Soft, Modifier.padding(horizontal = 4.dp), lines = 2)
            Spacer(Modifier.height(14.dp))
            val daily = r["daily"].items
            Columns(daily)
            Spacer(Modifier.height(8.dp))
            Under(daily) { it.dayOfWeek.getDisplayName(java.time.format.TextStyle.SHORT, java.util.Locale.ENGLISH) }
            Spacer(Modifier.height(12.dp))
            Legend("Games" to Orange, "Everything else" to Blue)
            Spacer(Modifier.height(12.dp))
            Column(Modifier.weight(1.3f).verticalScroll(rememberScrollState()), Arrangement.spacedBy(10.dp)) {
                for (c in r["changed"].items) Note(c["slower"].flag, c["title"].text ?: "", "${whole(c["fps"])} fps since ${c["since"].text}, was ${whole(c["was"])}")
                r["power_losses"].long?.takeIf { it > 0 }?.let { Note(true, "The PC went off without shutting down", if (it == 1L) "Once" else "$it times") }
                r["crashes"].long?.takeIf { it > 0 }?.let { Note(true, if (it == 1L) "1 crash" else "$it crashes", "") }
                for (g in r["games"].items) {
                    val fps = g["fps"].number; val usual = g["usual"].number
                    Note(false, g["title"].text ?: "", time(g["seconds"].long ?: 0) + (if (fps != null) ", ${Math.round(fps)} fps" else "") + if (fps != null && usual != null && kotlin.math.abs(fps - usual) >= 3) ", usually ${Math.round(usual)}" else "")
                }
                for (a in r["apps"].items) Note(false, a["title"].text ?: "", time(a["seconds"].long ?: 0))
            }
        }
        Card(Modifier.weight(1.3f).fillMaxHeight(), pad = 16.dp) {
            // The copy on the server is short and only as a whole.
            if (online || sample != null) Choice(Kinds, kind) { kind = it }
            Field(search, "Search the timeline", Modifier.fillMaxWidth().padding(vertical = 10.dp)) { search = it.take(60) }
            if (all.isEmpty()) Words(if (search.isEmpty() && kind == null) "Nothing so far. Sessions, updates and crashes appear here." else "Nothing found.", 15.sp, Soft, Modifier.padding(4.dp), lines = 2)
            val form = java.time.format.DateTimeFormatter.ofPattern("EEE d MMM, HH:mm", java.util.Locale.ENGLISH)
            Column(Modifier.verticalScroll(rememberScrollState()), Arrangement.spacedBy(14.dp)) {
                for (e in all) Row(Modifier.fillMaxWidth()) {
                    Box(Modifier.weight(1f)) { Note(e["kind"].text in setOf("crash", "hang", "power_loss", "unusual"), e["title"].text ?: "", e["text"].text ?: "", e["kind"].text == "game") }
                    Words(e["at"].long?.let { moment(it).format(form) } ?: "", 13.sp, Soft)
                }
            }
        }
    }
}

@Composable
private fun Note(bad: Boolean, title: String, text: String, game: Boolean = false) = Row(Modifier.fillMaxWidth(), Arrangement.spacedBy(12.dp)) {
    if (bad || game) Icon(if (bad) "alert-triangle" else "device-gamepad-2", 20.dp, if (bad) Orange else Soft)
    else Box(Modifier.size(20.dp), Alignment.Center) { Box(Modifier.size(6.dp).background(Faint, RoundedCornerShape(3.dp))) }
    Column { Words(title, 15.sp); if (text.isNotEmpty()) Words(text, 14.sp, Soft, lines = 2) }
}

/** Months and years, which only Luma Server has. It answers whether the PC is on or not. */
@Composable
private fun History(hub: Hub, span: Int, sample: JsonElement?) {
    var past by remember { mutableStateOf(sample) }
    var problem by remember { mutableStateOf<String?>(null) }
    if (sample == null) LaunchedEffect(span) {
        past = null
        while (true) {
            try { past = hub.history(span); problem = null } catch (e: LinkError) { problem = words(e.code) }
            delay(if (problem != null) 10_000 else 300_000)
        }
    }
    val r = past ?: return Words(problem ?: "Reading", 16.sp, Soft, Modifier.padding(6.dp))
    val before = r["before"]["seconds"].number
    Row(Modifier.fillMaxSize(), Arrangement.spacedBy(16.dp)) {
        Card(Modifier.weight(1.3f).fillMaxHeight(), "Time at the PC") {
            val total = r["now"]["seconds"].long ?: 0
            Words(time(total), 28.sp)
            val known = r["known"].long ?: 0
            Words("${time(r["now"]["games"].long ?: 0)} of it in games" + if (before != null && before > 0) Math.round((total / before - 1) * 100).let { ", ${if (it > 0) "+" else ""}$it% on the $span days before" }
                else if (known in 1 until span) ". Recorded for $known ${if (known == 1L) "day" else "days"}" else "", 14.sp, Soft, lines = 2)
            Spacer(Modifier.height(18.dp))
            val bars = r["bars"].items
            Columns(bars)
            if (bars.size in 2..14) {
                Spacer(Modifier.height(8.dp))
                val form = java.time.format.DateTimeFormatter.ofPattern(if (r["unit"].text == "month") "MMM" else "d MMM", java.util.Locale.ENGLISH)
                Under(bars) { it.format(form) }
            }
            Spacer(Modifier.height(14.dp))
            Legend("Games" to Orange, "Everything else" to Blue)
        }
        Column(Modifier.weight(1f).fillMaxHeight(), Arrangement.spacedBy(16.dp)) {
            Card(Modifier.fillMaxWidth().weight(1f), "Changed for good", 16.dp) {
                val all = r["findings"].items
                if (all.isEmpty()) Words(if ((r["known"].long ?: 0) < 42) "Nothing so far. The last two weeks are compared with the months before them, which takes about six weeks of data." else "Nothing. The last two weeks are like the months before.", 15.sp, Soft, Modifier.padding(4.dp), lines = 4)
                Column(Modifier.verticalScroll(rememberScrollState())) {
                    for (f in all) Row(Modifier.fillMaxWidth().padding(vertical = 8.dp), Arrangement.spacedBy(12.dp)) {
                        Icon("alert-triangle", 20.dp, if (f["open"].flag) Orange else Faint)
                        Column {
                            Words(f["title"].text ?: "", 15.sp); Words(f["text"].text ?: "", 14.sp, Soft, lines = 2)
                            Words(if (f["open"].flag) "Since ${f["since"].text}" else "Over", 13.sp, Faint)
                        }
                    }
                }
            }
            Card(Modifier.fillMaxWidth().weight(1f), if (before != null) "Changed most" else "Used most", 16.dp) {
                Column(Modifier.verticalScroll(rememberScrollState())) {
                    for (a in r["apps"].items) Row(Modifier.fillMaxWidth().padding(8.dp)) {
                        Words(a["title"].text ?: "", 15.sp, modifier = Modifier.weight(1f))
                        val now = a["seconds"].long ?: 0; val change = a["before"].long?.let { now - it }
                        Words(if (now == 0L) "0 min" else time(now), 15.sp, Soft)
                        if (change != null) Words(if (kotlin.math.abs(change) < 60) "same" else (if (change > 0) "+" else "−") + time(kotlin.math.abs(change)), 15.sp, modifier = Modifier.width(110.dp), align = TextAlign.End)
                    }
                }
            }
        }
    }
}

@Composable
private fun Legend(vararg entries: Pair<String, Color>) = Row(horizontalArrangement = Arrangement.spacedBy(18.dp)) {
    for ((name, color) in entries) Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(7.dp)) {
        Box(Modifier.size(14.dp, 4.dp).background(color, RoundedCornerShape(2.dp))); Words(name, 13.sp, Soft)
    }
}

@Composable
private fun Games(r: JsonElement, pick: (String) -> Unit) = Row(Modifier.fillMaxSize(), Arrangement.spacedBy(16.dp)) {
    val games = r["games"].items
    val now = LocalNow.current()
    val chosen = r["game"].text
    Card(Modifier.weight(1f).fillMaxHeight(), pad = 10.dp) {
        if (games.isEmpty()) Words("No games in this time.", 15.sp, Soft, Modifier.padding(10.dp))
        Column(Modifier.verticalScroll(rememberScrollState())) {
            for (g in games) {
                val mine = g["app"].text == chosen
                Row(Modifier.fillMaxWidth().semantics { selected = mine }.touch(label = g["title"].text, rest = if (mine) Lifted else Color.Transparent) { g["app"].text?.let(pick) }.padding(12.dp), verticalAlignment = Alignment.CenterVertically) {
                    Column(Modifier.weight(1f)) {
                        Words(g["title"].text ?: "", 16.sp); Spacer(Modifier.height(3.dp))
                        Words("${time(g["seconds"].long ?: 0)} · ${ago(now - (g["last"].long ?: now))}", 13.sp, Soft)
                    }
                    Words(g["fps"].number?.let { "${Math.round(it)} fps" } ?: "", 14.sp, Soft)
                }
            }
        }
    }
    Column(Modifier.weight(1.8f).fillMaxHeight(), Arrangement.spacedBy(16.dp)) {
        val plays = r["plays"].items
        val frames = r["frames"].items
        Card(Modifier.fillMaxWidth().weight(1.1f)) {
            Row(Modifier.fillMaxWidth()) {
                Words(games.firstOrNull { it["app"].text == chosen }["title"].text ?: "Frame rate", 19.sp, modifier = Modifier.weight(1f))
                Legend("Frame rate" to Blue, "1% low" to Orange)
            }
            Spacer(Modifier.height(14.dp))
            if (frames.size < 2) Words(when (r["fps"].text) {
                "denied" -> "The PC may not read frame rates yet. Open Activity there and press Allow."
                "missing", "failed" -> "The PC could not measure frame rates."
                else -> "No frame rates recorded for this game yet."
            }, 15.sp, Soft, lines = 3)
            else Lines(listOf(Blue to frames.map { it["fps"].number }, Orange to frames.map { it["low"].number }), Modifier.fillMaxWidth().weight(1f))
        }
        Card(Modifier.fillMaxWidth().weight(1f), pad = 14.dp) {
            Cells("Session", "Length", "Frame rate", "1% low", "Heat", first = 1.3f, color = Soft, size = 13)
            Column(Modifier.verticalScroll(rememberScrollState())) {
                for (p in plays) {
                    val seconds = p["seconds"].long ?: 0
                    Cells(ago(now - (p["start"].long ?: now) - seconds * 1000), time(seconds), whole(p["typical"].let { it ?: p["average"] }), whole(p["low"]),
                        p["temperature"].number?.let { "${Math.round(it)}°C" } ?: "–", first = 1.3f)
                }
            }
        }
    }
}
