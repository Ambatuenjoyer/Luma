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

private enum class View(val title: String) { Now("Now"), Apps("Apps"), Games("Games") }

/** The desktop's Activity panel, read from the same report. */
@Composable
fun ActivityScreen(hub: Hub, sample: JsonElement? = null, start: Int = 0) = Column(Modifier.fillMaxSize(), Arrangement.spacedBy(16.dp)) {
    var view by remember { mutableStateOf(View.entries[start]) }
    var days by remember { mutableIntStateOf(7) }
    var game by remember { mutableStateOf<String?>(null) }
    var report by remember { mutableStateOf(sample) }
    var problem by remember { mutableStateOf<String?>(null) }
    val online = hub.seen.status == Status.Online
    if (sample == null) LaunchedEffect(days, game, online, view == View.Now) {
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
        Choice(View.entries.map { it to it.title }, view, Modifier.weight(1f)) { view = it }
        if (view != View.Now) Choice(listOf(1 to "Today", 7 to "7 days", 30 to "30 days"), days) { days = it }
    }
    val r = report
    when {
        problem != null -> Words(problem!!, 16.sp, Soft, Modifier.padding(6.dp), lines = 3)
        r == null -> Words(if (online) "Reading" else "The PC is not connected.", 16.sp, Soft, Modifier.padding(6.dp))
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
                    Words(if (u["open"].flag) "Now" else ago(now - (u["until"].long ?: now)), 13.sp, Faint)
                }
            }
        }
    }
}

@Composable
private fun Apps(r: JsonElement, days: Int) = Row(Modifier.fillMaxSize(), Arrangement.spacedBy(16.dp)) {
    val apps = r["apps"].items
    val most = apps.maxOfOrNull { it["seconds"].number ?: 0.0 } ?: 0.0
    Card(Modifier.weight(1.4f).fillMaxHeight(), "Time in front", 16.dp) {
        if (apps.isEmpty()) Words("Nothing recorded in this time.", 15.sp, Soft, Modifier.padding(4.dp))
        Column(Modifier.verticalScroll(rememberScrollState())) {
            for (a in apps) Column(Modifier.fillMaxWidth().padding(8.dp)) {
                Row { Words(a["title"].text ?: "", 15.sp, modifier = Modifier.weight(1f)); Words(time(a["seconds"].long ?: 0), 15.sp, Soft) }
                Spacer(Modifier.height(7.dp))
                Bar(((a["seconds"].number ?: 0.0) / most).toFloat(), if (a["game"].flag) Orange else Blue, Modifier.fillMaxWidth())
            }
        }
    }
    val daily = r["daily"].items
    Card(Modifier.weight(1f).fillMaxHeight(), if (days == 1) "Today" else "Per day", 20.dp) {
        val total = daily.sumOf { it["seconds"].long ?: 0 }
        Words(time(total), 28.sp)
        Words("${time(daily.sumOf { it["games"].long ?: 0 })} of it in games", 14.sp, Soft)
        Spacer(Modifier.height(18.dp))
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
        if (daily.size in 2..10) {
            Spacer(Modifier.height(8.dp))
            Row(Modifier.fillMaxWidth(), Arrangement.spacedBy(10.dp)) {
                for (d in daily) Words(runCatching { java.time.LocalDate.parse(d["day"].text).dayOfWeek.getDisplayName(java.time.format.TextStyle.SHORT, java.util.Locale.ENGLISH) }.getOrDefault(""), 12.sp, Soft, Modifier.weight(1f), align = TextAlign.Center)
            }
        }
        Spacer(Modifier.height(14.dp))
        Legend("Games" to Orange, "Everything else" to Blue)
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
