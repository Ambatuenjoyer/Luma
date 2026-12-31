package luma.tablet

import android.graphics.Bitmap
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.Image
import androidx.compose.foundation.layout.*
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clipToBounds
import androidx.compose.ui.draw.scale
import androidx.compose.ui.graphics.*
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlinx.serialization.json.JsonElement
import luma.link.*
import java.time.format.DateTimeFormatter

/** What the idle screen is about. [app] is the PC's name for the program, [steam] is set for a Steam game. */
data class Subject(val title: String, val app: String?, val steam: String?, val game: Boolean)

private fun plain(name: String) = name.lowercase().filter { it.isLetterOrDigit() }

/** The running game, otherwise the program in front. */
fun subject(state: JsonElement?, games: List<Key> = emptyList()): Subject? {
    val game = gameName(state)
    if (game != null) return Subject(game, state["game"].text, state["playing"]["id"].text ?: games.find { plain(it.label) == plain(game) }?.id, true)
    val app = state["front"]["app"].text ?: state["foreground"].text ?: return null
    return Subject(state["front"]["title"].text ?: app.replace('_', ' ').replaceFirstChar(Char::uppercase), app, null, false)
}

/** A tiny copy, drawn large, is a soft glow in the picture's own colours. */
private fun glow(icon: ImageBitmap) = Bitmap.createScaledBitmap(icon.asAndroidBitmap(), 5, 5, true).asImageBitmap()

/**
 * After a while without a touch: the picture of what runs, with the PC's readings. The picture fades into black, changes
 * between top and bottom, and everything moves a little every minute, because the same bright spot for hours marks the screen.
 */
@Composable
fun Showcase(hub: Hub, minute: Long) = BoxWithConstraints(Modifier.fillMaxSize().clipToBounds()) {
    val state = hub.seen.state
    val about = subject(state, hub.games.orEmpty()) ?: return@BoxWithConstraints
    val wide by produceState<ImageBitmap?>(null, about.steam, hub.options.covers) { value = about.steam?.takeIf { hub.options.covers }?.let { hub.covers.wide(it) } }
    LaunchedEffect(about.app, hub.seen.status) { about.app?.let { hub.fetchIcon(it) } }
    val icon = hub.icon?.takeIf { it.first == about.app }?.second
    val below = minute / 6 % 2 == 1L
    val (x, y) = shift(minute)
    val high = maxWidth * 620 / 1920
    Box(Modifier.fillMaxWidth().height(high).align(if (below) Alignment.BottomCenter else Alignment.TopCenter).clipToBounds(), Alignment.Center) {
        val art = wide
        if (art != null) Image(art, null, Modifier.fillMaxSize().scale(1.05f).offset((x * 4).dp, y.dp).alpha(.85f), contentScale = ContentScale.Crop)
        else if (icon != null) {
            val soft = remember(icon) { glow(icon) }
            Image(soft, null, Modifier.fillMaxSize().alpha(.35f), contentScale = ContentScale.FillBounds, filterQuality = FilterQuality.High)
            Image(icon, null, Modifier.size(168.dp).offset((x * 6).dp, (y * 3).dp).alpha(.9f))
        } else Box(Modifier.offset((x * 6).dp, (y * 3).dp)) { Icon(if (about.game) "device-gamepad-2" else "device-desktop", 120.dp, Lifted) }
        val fade = listOf(Color.Transparent, Ground.copy(alpha = .15f), Ground)
        Canvas(Modifier.fillMaxSize()) { drawRect(Brush.verticalGradient(if (below) fade.reversed() else fade)) }
    }
    Column(Modifier.align(if (below) Alignment.TopCenter else Alignment.BottomCenter).fillMaxWidth().height(maxHeight - high + 40.dp).padding(horizontal = 48.dp, vertical = 28.dp).offset((x * 3).dp, (y * 2).dp),
        Arrangement.SpaceBetween) {
        Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.Bottom) {
            Column(Modifier.weight(1f)) {
                Words(about.title, 38.sp)
                val since = state["play"]["since"].long.takeIf { about.game }
                Words(since?.let { time((ticking(30_000) - hub.seen.skew - it).coerceAtLeast(0) / 1000) } ?: hub.pairing?.name ?: " ", 16.sp, Soft, Modifier.padding(top = 4.dp))
            }
            Words(moment(minute * 60_000).format(DateTimeFormatter.ofPattern("HH:mm")), 46.sp, Soft)
        }
        Readings(state)
        val media = state["media"]
        Words(if (media["playing"].flag) listOfNotNull(media["title"].text, media["artist"].text).joinToString(" · ").ifEmpty { " " } else " ", 16.sp, Soft)
    }
}

@Composable
private fun Readings(state: JsonElement?) = Row(Modifier.fillMaxWidth(), Arrangement.SpaceBetween, Alignment.Bottom) {
    val play = state["play"]; val h = state["hardware"]; val gpu = h["gpu"]
    fun fps(v: JsonElement?) = v.number?.let { "${Math.round(it)}" }
    fun percent(v: JsonElement?) = v.number?.let { "${Math.round(it)}%" }
    fun degrees(v: JsonElement?) = v.number?.let { "${Math.round(it)}°C" }
    val all = listOfNotNull(
        fps(play["fps"])?.let { Triple(it, "fps", listOfNotNull(fps(play["average"])?.let { v -> "average $v" }, fps(play["low"])?.let { v -> "1% low $v" }).joinToString(", ")) },
        percent(h["cpu"]["percent"])?.let { Triple(it, "Processor", degrees(h["cpu"]["temperature"])) },
        percent(gpu["percent"])?.let { Triple(it, "Graphics", degrees(gpu["temperature"])) },
        h["memory"]["used"].number?.let { Triple(size(it), "Memory", h["memory"]["total"].number?.let { t -> "of ${size(t)}" }) },
        gpu["memory_used"].number?.let { Triple(size(it), "Video memory", gpu["memory_total"].number?.let { t -> "of ${size(t)}" }) },
    )
    for ((value, name, more) in all) Column {
        Words(value, if (name == "fps") 60.sp else 34.sp)
        Words(name, 15.sp, Soft, Modifier.padding(top = 2.dp))
        Words(more?.ifEmpty { null } ?: " ", 13.sp, Soft, Modifier.padding(top = 2.dp))
    }
}
