package luma.tablet

import androidx.compose.foundation.*
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.grid.GridCells
import androidx.compose.foundation.lazy.grid.LazyVerticalGrid
import androidx.compose.foundation.lazy.grid.items
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.*
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.semantics.*
import androidx.compose.ui.state.ToggleableState
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlinx.coroutines.delay
import luma.link.*

private val Hues = listOf(0xFFFF0000, 0xFFFFFF00, 0xFF00FF00, 0xFF00FFFF, 0xFF0000FF, 0xFFFF00FF, 0xFFFF0000).map { Color(it) }
/** What white looks like from warm to cold, roughly. */
private val Whites = listOf(2000f to Color(0xFFFF8B14), 2700f to Color(0xFFFFA757), 4000f to Color(0xFFFFD1A3), 6500f to Color(0xFFFFFEFA), 9000f to Color(0xFFD6E1FF))
private val Swatches = listOf("#FF3B30", "#FF8000", "#FFC400", "#34C759", "#00C2C7", "#0A6CFF", "#8A3FFC", "#FF2D92")

private fun white(kelvin: Float): Color {
    val after = Whites.indexOfFirst { it.first >= kelvin }.let { if (it < 0) Whites.size - 1 else it.coerceAtLeast(1) }
    val (a, b) = Whites[after - 1] to Whites[after]
    return lerp(a.second, b.second, ((kelvin - a.first) / (b.first - a.first)).coerceIn(0f, 1f))
}
private fun hsv(hex: String?) = FloatArray(3).also { v -> runCatching { android.graphics.Color.colorToHSV(android.graphics.Color.parseColor(hex ?: "#FFFFFF"), v) } }
private fun hex(hue: Float, strength: Float) = "#%06X".format(android.graphics.Color.HSVToColor(floatArrayOf(hue, strength, 1f)) and 0xFFFFFF)

/** The lamp's colour, or null while something moves on it. */
private fun tint(l: Look): Color? = if (l.moving) null else l.kelvin?.takeIf { it > 0 }?.let { white(it.toFloat()) } ?: l.color?.let { runCatching { Color(android.graphics.Color.parseColor(it)) }.getOrNull() }

private fun says(lamp: Lamp): String = when {
    !lamp.there -> "Not reachable"
    lamp.busy != null -> "Left to ${lamp.busy}"
    !lamp.own -> "Lit by itself"
    lamp.look.on != true -> "Off"
    lamp.look.effect == SCREEN -> "Follows the screen"
    lamp.look.moving -> lamp.effectName ?: lamp.look.effect!!.replaceFirstChar(Char::uppercase)
    else -> lamp.look.brightness?.let { "$it%" } ?: "On"
}

@Composable
fun LightsScreen(hub: Hub) {
    val lights = hub.lights
    LaunchedEffect(hub.hasServer) { while (true) { lights.look(); delay(4_000) } }
    LaunchedEffect(hub.seen.status) { if (hub.seen.status == Status.Online && lights.effects.isEmpty()) lights.load() }
    val all = lights.all
    var chosen by remember { mutableStateOf<String?>(null) }
    val lamp = all.find { it.id == chosen } ?: all.firstOrNull()
    if (lamp == null) return Column(Modifier.fillMaxSize(), Arrangement.Center, Alignment.CenterHorizontally) {
        Icon("bulb", 44.dp, Faint)
        Spacer(Modifier.height(14.dp))
        Words(when {
            !lights.known -> "Luma on the PC has to be updated for this page."
            hub.seen.status == Status.Online -> "Luma has not found any lamps yet."
            lights.trouble != null -> words(lights.trouble!!)
            hub.hasServer -> "The PC is away. Lamps without it need Home Assistant on Luma Server."
            else -> "The PC is away."
        }, 17.sp, Soft, lines = 2, align = TextAlign.Center)
    }
    BoxWithConstraints(Modifier.fillMaxSize()) {
        if (maxWidth > maxHeight) Row(horizontalArrangement = Arrangement.spacedBy(16.dp)) {
            Column(Modifier.weight(1f).fillMaxHeight(), Arrangement.spacedBy(16.dp)) {
                Lamps(hub, all, lamp, Modifier.fillMaxWidth().weight(1f)) { chosen = it.id }
                Scenes(hub, Modifier.fillMaxWidth())
            }
            OneLamp(hub, lamp, Modifier.weight(1.15f).fillMaxHeight())
        } else Column(verticalArrangement = Arrangement.spacedBy(16.dp)) {
            Lamps(hub, all, lamp, Modifier.fillMaxWidth().weight(.7f)) { chosen = it.id }
            Scenes(hub, Modifier.fillMaxWidth())
            OneLamp(hub, lamp, Modifier.fillMaxWidth().weight(1f))
        }
    }
}

@Composable
private fun Lamps(hub: Hub, all: List<Lamp>, now: Lamp, modifier: Modifier, pick: (Lamp) -> Unit) = Card(modifier, pad = 12.dp) {
    Row(Modifier.fillMaxWidth().padding(start = 8.dp, bottom = 6.dp), verticalAlignment = Alignment.CenterVertically) {
        Words("Lamps", 14.sp, Soft, Modifier.weight(1f))
        Push("All off", icon = "power", on = all.any { it.look.on == true && it.there && it.own }) { hub.lights.off() }
    }
    hub.lights.trouble?.let { Words(words(it), 13.sp, Orange, Modifier.padding(8.dp, 0.dp, 8.dp, 6.dp), lines = 2) }
    Column(Modifier.verticalScroll(rememberScrollState()), Arrangement.spacedBy(4.dp)) {
        for (l in all) Row(Modifier.fillMaxWidth().height(68.dp).semantics { selected = l.id == now.id }.touch(label = l.name, rest = if (l.id == now.id) Raised else Color.Transparent) { pick(l) }.padding(start = 14.dp, end = 10.dp),
            Arrangement.spacedBy(14.dp), Alignment.CenterVertically) {
            val on = l.look.on == true && l.there
            if (on && l.look.moving) Box(Modifier.size(26.dp).background(Brush.sweepGradient(Hues), RoundedCornerShape(50))) else Icon("bulb", 26.dp, if (on) tint(l.look) ?: Ink else Faint)
            Column(Modifier.weight(1f)) { Words(l.name, 16.sp, if (l.there) Ink else Soft); Spacer(Modifier.height(2.dp)); Words(says(l), 13.sp, Soft) }
            Switch(on, l.name, way(l, Look(on = !on)) != null && l.there && l.busy == null) { hub.lights.set(l, Look(on = it)) }
        }
    }
}

@Composable
private fun Switch(on: Boolean, label: String, can: Boolean, change: (Boolean) -> Unit) =
    Box(Modifier.size(64.dp, 48.dp).semantics { contentDescription = "Switch $label"; toggleableState = ToggleableState(on) }.touch(can, "Switch $label") { change(!on) }, Alignment.Center) {
        Box(Modifier.size(46.dp, 26.dp).background(if (on && can) Ink else Lifted, RoundedCornerShape(50)).padding(4.dp), if (on) Alignment.CenterEnd else Alignment.CenterStart) {
            Box(Modifier.size(18.dp).background(if (!can) Faint else if (on) Color.Black else Soft, RoundedCornerShape(50)))
        }
    }

@OptIn(ExperimentalLayoutApi::class)
@Composable
private fun Scenes(hub: Hub, modifier: Modifier) {
    val scenes = hub.lights.scenes
    if (scenes.isEmpty()) return
    Card(modifier.heightIn(max = 230.dp), "Scenes") {
        FlowRow(Modifier.verticalScroll(rememberScrollState()), Arrangement.spacedBy(8.dp), Arrangement.spacedBy(8.dp)) {
            for (s in scenes) {
                val lit = s.op != Lights.HOME && active(s, hub.seen.state)
                val can = s.op == Lights.HOME || works(s, hub.seen, hub.scopes)
                Box(Modifier.semantics { selected = lit }) { Push(s.label, icon = if (s in hub.done) "check" else null, strong = lit, on = can && s !in hub.busy) { hub.lights.scene(s) } }
            }
        }
    }
}

private enum class Part(val title: String) { Color("Color"), White("White"), Effect("Effects") }

@Composable
private fun OneLamp(hub: Hub, lamp: Lamp, modifier: Modifier) = Card(modifier) {
    val lights = hub.lights; val look = lamp.look
    val can = lamp.there && lamp.busy == null
    // Effects are made by the PC.
    val parts = listOfNotNull(Part.Color.takeIf { lamp.colors }, Part.White.takeIf { lamp.whites != null }, Part.Effect.takeIf { lamp.pc != null && hub.seen.status == Status.Online })
    var picked by remember(lamp.id) { mutableStateOf<Part?>(null) }
    val part = picked?.takeIf { it in parts } ?: (if (look.moving) Part.Effect else if ((look.kelvin ?: 0) > 0) Part.White else Part.Color).takeIf { it in parts } ?: parts.firstOrNull()
    Words(lamp.name, 24.sp); Spacer(Modifier.height(2.dp)); Words(says(lamp), 14.sp, Soft)
    if (lamp.dims) Row(Modifier.padding(top = 8.dp), verticalAlignment = Alignment.CenterVertically) {
        Icon("sun", 22.dp, Soft)
        Slide((look.brightness ?: 0) / 100f, "Brightness", Modifier.weight(1f), can) { lights.set(lamp, Look(brightness = Math.round(it * 100).coerceIn(1, 100))) }
        Words(look.brightness?.let { "$it%" } ?: "–", 15.sp, Soft, Modifier.width(52.dp), align = TextAlign.End)
    }
    if (part == null) return@Card
    Spacer(Modifier.height(8.dp))
    Choice(parts.map { it to it.title }, part) { picked = it }
    Spacer(Modifier.height(12.dp))
    when (part) {
        Part.Color -> {
            val now = hsv(look.color)
            Pad(if (tint(look) != null && (look.kelvin ?: 0) == 0) Offset(now[0] / 360f, now[1]) else null, "Color", can, Modifier.fillMaxWidth().weight(1f), listOf(Brush.horizontalGradient(Hues), Brush.verticalGradient(listOf(Color.White, Color.White.copy(alpha = 0f))))) {
                lights.set(lamp, Look(color = hex(it.x * 360f, it.y)))
            }
            Spacer(Modifier.height(14.dp))
            Row(Modifier.fillMaxWidth(), Arrangement.SpaceBetween) {
                for (s in Swatches) Box(Modifier.size(48.dp).semantics { contentDescription = "Color $s" }.touch(can, "Color $s", RoundedCornerShape(50)) { lights.set(lamp, Look(color = s)) }, Alignment.Center) {
                    Box(Modifier.size(34.dp).background(Color(android.graphics.Color.parseColor(s)), RoundedCornerShape(50)).then(if (look.color == s && !look.moving) Modifier.border(3.dp, Ink, RoundedCornerShape(50)) else Modifier))
                }
            }
        }
        Part.White -> {
            val range = lamp.whites!!; val wide = range.endInclusive - range.start
            val kelvin = look.kelvin?.takeIf { it > 0 }
            Pad(kelvin?.let { Offset(((it - range.start) / wide).coerceIn(0f, 1f), .5f) }, "White", can, Modifier.fillMaxWidth().height(120.dp), listOf(Brush.horizontalGradient((0..8).map { white(range.start + wide * it / 8) })), flat = true) {
                lights.set(lamp, Look(kelvin = Math.round((range.start + wide * it.x) / 50) * 50))
            }
            Row(Modifier.fillMaxWidth().padding(top = 10.dp)) {
                Words("Warm", 14.sp, Soft, Modifier.weight(1f)); Words(kelvin?.let { "$it K" } ?: "", 14.sp); Words("Cold", 14.sp, Soft, Modifier.weight(1f), align = TextAlign.End)
            }
        }
        Part.Effect -> LazyVerticalGrid(GridCells.Adaptive(150.dp), Modifier.fillMaxWidth().weight(1f), horizontalArrangement = Arrangement.spacedBy(8.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
            items(listOf(Triple(SCREEN, "DreamView", false)) + lights.effects, key = { it.first }) { (id, name, favorite) ->
                val lit = look.effect == id
                Row(Modifier.fillMaxWidth().height(56.dp).semantics { selected = lit }.touch(can, name, rest = if (lit) Ink else Raised) { lights.set(lamp, Look(effect = id)) }.padding(horizontal = 14.dp), Arrangement.spacedBy(8.dp), Alignment.CenterVertically) {
                    Words(name, 14.sp, if (lit) Color.Black else if (can) Ink else Faint, Modifier.weight(1f), lines = 2)
                    if (favorite) Icon("star", 15.dp, if (lit) Color.Black else Soft)
                }
            }
        }
    }
}

/** A field to pick from with a finger. [value] is from 0 to 1 in both directions, or null when nothing in it is shown. */
@Composable
private fun Pad(value: Offset?, label: String, on: Boolean, modifier: Modifier, colors: List<Brush>, flat: Boolean = false, change: (Offset) -> Unit) {
    var held by remember { mutableStateOf<Offset?>(null) }
    val send by rememberUpdatedState(change)
    Canvas(modifier.clip(RoundedCornerShape(14.dp)).semantics { contentDescription = label }.pointerInput(on) {
        if (on) awaitEachGesture {
            fun at(p: Offset) = Offset((p.x / size.width).coerceIn(0f, 1f), if (flat) .5f else (p.y / size.height).coerceIn(0f, 1f))
            val down = awaitFirstDown()
            held = at(down.position); send(held!!)
            while (true) {
                val next = awaitPointerEvent().changes.firstOrNull { it.id == down.id } ?: break
                if (!next.pressed) break
                val to = at(next.position)
                if (to != held) { held = to; send(to) }
                next.consume()
            }
            held = null
        }
    }) {
        for (c in colors) drawRect(c, alpha = if (on) 1f else .3f)
        (held ?: value)?.let {
            val r = 13.dp.toPx(); val p = Offset((it.x * size.width).coerceIn(r + 4, size.width - r - 4), (it.y * size.height).coerceIn(r + 4, size.height - r - 4))
            drawCircle(Color.Black.copy(alpha = .5f), r + 2.dp.toPx(), p, style = Stroke(2.dp.toPx())); drawCircle(Color.White, r, p, style = Stroke(3.dp.toPx()))
        }
    }
}
