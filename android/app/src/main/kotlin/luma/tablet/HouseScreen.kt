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
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlinx.coroutines.delay
import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.JsonNull
import luma.link.*

/** Unraid and the services at home, as Luma Server sees them. The PC has no part in it. Nothing here can be changed. */
@Composable
fun HouseScreen(hub: Hub) {
    LaunchedEffect(Unit) { while (true) { hub.look(); delay(20_000) } }
    val all = hub.house ?: return Words("Luma Server does not answer.", 16.sp, Soft, Modifier.padding(6.dp))
    val unraid = all["unraid"].takeIf { it != null && it !is JsonNull }
    val services = all["services"].items
    val now = ticking(30_000)
    Column(Modifier.fillMaxSize(), Arrangement.spacedBy(16.dp)) {
        if (hub.houseLost) Words("Luma Server does not answer. This is from ${ago(now - (all["at"].long ?: now)).replaceFirstChar(Char::lowercase)}.", 14.sp, Soft, Modifier.padding(horizontal = 6.dp))
        Row(Modifier.fillMaxSize(), Arrangement.spacedBy(16.dp)) {
            if (unraid != null) Drives(unraid, Modifier.weight(1.4f).fillMaxHeight())
            val containers = unraid["containers"].items
            if (containers.isNotEmpty() || services.isNotEmpty()) Column(Modifier.weight(1f).fillMaxHeight(), Arrangement.spacedBy(16.dp)) {
                if (services.isNotEmpty()) Card(Modifier.fillMaxWidth().weight(1f), "Services", 16.dp) {
                    Column(Modifier.verticalScroll(rememberScrollState())) {
                        for (s in services.sortedBy { it["up"].flag || it["up"] is JsonNull }) {
                            val since = s["since"].long?.let { now - it }; val away = s["away"].long ?: 0
                            val text = if (s["up"] is JsonNull) "Not asked yet" else if (!s["up"].flag) since?.let { "Has not answered for ${lasting(it)}" } ?: "Does not answer"
                                else if (away > 0) "Away for ${time(away)} in 30 days" else "No outage in 30 days"
                            Line(s["name"].text ?: "", text, if (s["up"] is JsonNull) Faint else if (s["up"].flag) Good else Orange, s["ms"].long?.let { "$it ms" } ?: "")
                        }
                    }
                }
                if (containers.isNotEmpty()) Card(Modifier.fillMaxWidth().weight(1f), "Containers, ${containers.count { it["running"].flag }} of ${containers.size} running", 16.dp) {
                    Column(Modifier.verticalScroll(rememberScrollState())) {
                        for (c in containers.sortedBy { !it["running"].flag }) Line(c["name"].text ?: "", c["text"].text ?: "", if (c["running"].flag) Good else Faint, "")
                    }
                }
            }
        }
    }
}

private fun lasting(ms: Long) = time((ms / 1000).coerceAtLeast(0))

@Composable
private fun Line(name: String, text: String, color: Color, end: String) = Row(Modifier.fillMaxWidth().padding(horizontal = 4.dp, vertical = 8.dp), Arrangement.spacedBy(12.dp), Alignment.CenterVertically) {
    Box(Modifier.size(8.dp).background(color, RoundedCornerShape(4.dp)))
    Column(Modifier.weight(1f)) { Words(name, 15.sp); if (text.isNotEmpty()) Words(text, 13.sp, Soft) }
    Words(end, 13.sp, Soft)
}

@Composable
private fun Drives(r: JsonElement, modifier: Modifier) = Card(modifier, "Unraid") {
    val problem = r["error"].text
    if (problem != null) return@Card Words(when (problem) {
        "unraid_refused_the_key" -> "Unraid does not accept the key. It has to be allowed to read the array."
        "unraid_has_no_api_here" -> "Unraid's API does not answer where it was looked for. It needs Unraid 7.2 or the Connect plugin, and the right UNRAID_PORT."
        else -> "Unraid's API is not reachable."
    }, 15.sp, Soft, lines = 4)
    val used = r["used"].number; val total = r["total"].number
    if (r["state"].text != "STARTED") Words("The array is not running", 22.sp, Orange)
    else if (used != null && total != null && total > 0) {
        Words("${size(total - used)} free", 28.sp)
        Spacer(Modifier.height(4.dp)); Words("${size(used)} of ${size(total)} used", 14.sp, Soft)
        Spacer(Modifier.height(12.dp)); Bar((used / total).toFloat(), if (used / total > .95) Orange else Blue, Modifier.fillMaxWidth())
    }
    r["check"].number?.let { Spacer(Modifier.height(12.dp)); Words("Parity check, ${Math.round(it)}% done", 14.sp, Soft) }
    Spacer(Modifier.height(14.dp))
    Column(Modifier.verticalScroll(rememberScrollState())) {
        for (d in r["drives"].items) Row(Modifier.fillMaxWidth().padding(vertical = 9.dp), Arrangement.spacedBy(14.dp), Alignment.CenterVertically) {
            Column(Modifier.width(120.dp)) {
                Words((d["name"].text ?: "").replaceFirstChar(Char::uppercase), 15.sp)
                if (!d["ok"].flag) Words("Has a problem", 13.sp, Orange)
            }
            val mine = d["used"].number; val all = d["total"].number
            if (mine != null && all != null && all > 0) {
                Bar((mine / all).toFloat(), if (mine / all > .95) Orange else Blue, Modifier.weight(1f))
                Words("${size(all - mine)} free", 14.sp, Soft, Modifier.width(110.dp), align = TextAlign.End)
            } else Spacer(Modifier.weight(1f))
            Words(d["temperature"].number?.let { "${Math.round(it)}°C" } ?: if (d["asleep"].flag) "Asleep" else "–", 14.sp, if (d["hot"].flag) Orange else Soft, Modifier.width(62.dp), align = TextAlign.End)
        }
    }
}
