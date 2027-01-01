package luma.tablet

import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.tween
import androidx.compose.foundation.*
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.awaitHorizontalTouchSlopOrCancellation
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsPressedAsState
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicText
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.composed
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.*
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.semantics.*
import androidx.compose.ui.text.PlatformTextStyle
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.Font
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.*

// Black is off on this screen, so the ground is black. The rest is what the desktop panels use.
val Ground = Color(0xFF000000)
val Panel = Color(0xFF111216)
val Raised = Color(0xFF1D1E23)
val Lifted = Color(0xFF2E2F36)
val Ink = Color(0xFFECEDF0)
val Soft = Color(0xFF9A9CA5)
val Faint = Color(0xFF5D5F68)
val Good = Color(0xFF9CCBA8)
val Bad = Color(0xFFFF8A7A)
val Blue = Color(0xFF2F8BF0)
val Orange = Color(0xFFF0652A)

private val glyphs = mapOf(
    "home" to 0xeac1, "layout-grid" to 0xedba, "device-gamepad-2" to 0xf1d2, "activity" to 0xed23, "settings" to 0xeb20,
    "player-play" to 0xed46, "player-pause" to 0xed45, "player-skip-forward" to 0xed49, "player-skip-back" to 0xed48,
    "volume" to 0xeb51, "volume-2" to 0xeb4f, "volume-3" to 0xeb50, "bulb" to 0xea51, "device-desktop" to 0xea89, "headphones" to 0xeabd,
    "terminal-2" to 0xebef, "power" to 0xeb0d, "apps" to 0xebb6, "bolt" to 0xea38, "pencil" to 0xeb04, "plus" to 0xeb0b, "x" to 0xeb55,
    "check" to 0xea5e, "search" to 0xfdaa, "chevron-left" to 0xea60, "chevron-right" to 0xea61, "alert-triangle" to 0xea06,
    "rocket" to 0xec45, "trash" to 0xeb41, "refresh" to 0xeb13, "device-tv" to 0xea8d, "music" to 0xeafc, "star" to 0xeb2e, "world" to 0xeb54,
    "folder" to 0xeaad, "file" to 0xeaa4, "photo" to 0xeb0a, "brand-steam" to 0xed6f, "brand-discord" to 0xece3, "brand-spotify" to 0xed03, "brand-youtube" to 0xec90,
    "microphone" to 0xeaf0, "moon" to 0xeaf8, "sun" to 0xeb30, "eye" to 0xea9a, "video" to 0xed22, "message" to 0xeaef, "lock" to 0xeae2,
    "sparkles" to 0xf6d7, "flame" to 0xec2c, "wifi" to 0xeb52, "wifi-off" to 0xecfa, "plug-connected" to 0xf00a, "cpu" to 0xef8e, "server" to 0xeb1f, "keyboard" to 0xebd6,
)
/** Icons a button can have. */
val choices = listOf("bolt", "player-play", "player-skip-back", "player-skip-forward", "volume", "volume-2", "volume-3", "headphones", "microphone", "music",
    "bulb", "sun", "moon", "flame", "sparkles", "device-desktop", "device-tv", "device-gamepad-2", "rocket", "power", "terminal-2", "keyboard", "folder", "world", "photo",
    "video", "message", "eye", "lock", "star", "apps", "settings", "brand-steam", "brand-discord", "brand-spotify", "brand-youtube")

val LocalIcons = staticCompositionLocalOf<FontFamily> { error("no icons") }

@Composable
fun WithIcons(content: @Composable () -> Unit) {
    val assets = LocalContext.current.assets
    CompositionLocalProvider(LocalIcons provides remember { FontFamily(Font("tabler-icons-300.ttf", assets)) }, content = content)
}

@Composable
fun Icon(name: String, size: Dp = 24.dp, color: Color = Ink, modifier: Modifier = Modifier) {
    // Icons are measured in dp: the system's text size does not apply to them.
    val points = with(androidx.compose.ui.platform.LocalDensity.current) { size.toSp() }
    BasicText(String(Character.toChars(glyphs[name] ?: glyphs.getValue("bolt"))), modifier.clearAndSetSemantics { },
        style = TextStyle(color, points, fontFamily = LocalIcons.current, lineHeight = points, platformStyle = PlatformTextStyle(includeFontPadding = false)))
}

@Composable
fun Words(text: String, size: TextUnit = 15.sp, color: Color = Ink, modifier: Modifier = Modifier, bold: Boolean = false, lines: Int = 1, align: TextAlign = TextAlign.Start) =
    BasicText(text, modifier, maxLines = lines, overflow = TextOverflow.Ellipsis,
        style = TextStyle(color, size, if (bold) FontWeight.SemiBold else FontWeight.Normal, textAlign = align, fontFeatureSettings = "tnum",
            platformStyle = PlatformTextStyle(includeFontPadding = false)))

/** Something to touch. It lights up under the finger, and does nothing while [on] is false. */
fun Modifier.touch(on: Boolean = true, label: String? = null, shape: Shape = RoundedCornerShape(12.dp), rest: Color = Color.Transparent, hold: (() -> Unit)? = null, act: () -> Unit) = composed {
    val source = remember { MutableInteractionSource() }
    val pressed by source.collectIsPressedAsState()
    val color by animateColorAsState(if (pressed) Lifted else rest, tween(if (pressed) 0 else 220), label = "touch")
    clip(shape).background(color, shape).combinedClickable(source, null, on, label, Role.Button, onLongClick = hold, onClick = act)
}

@Composable
fun Card(modifier: Modifier = Modifier, title: String? = null, pad: Dp = 20.dp, content: @Composable ColumnScope.() -> Unit) =
    Column(modifier.clip(RoundedCornerShape(18.dp)).background(Panel).border(1.dp, Color(0xFF202127), RoundedCornerShape(18.dp)).padding(pad)) {
        if (title != null) { Words(title, 14.sp, Soft); Spacer(Modifier.height(12.dp)) }
        content()
    }

@Composable
fun Round(icon: String, label: String, size: Dp = 56.dp, on: Boolean = true, filled: Boolean = false, act: () -> Unit) =
    Box(Modifier.size(size).semantics { contentDescription = label }.touch(on, label, RoundedCornerShape(50), if (filled) Ink else Color.Transparent, act = act), Alignment.Center) {
        Icon(icon, size * .46f, if (!on) Faint else if (filled) Color.Black else Ink)
    }

@Composable
fun Push(text: String, modifier: Modifier = Modifier, icon: String? = null, strong: Boolean = false, on: Boolean = true, act: () -> Unit) =
    Row(modifier.heightIn(min = 48.dp).touch(on, text, rest = if (strong && on) Ink else Raised, act = act).padding(horizontal = 18.dp, vertical = 12.dp),
        Arrangement.spacedBy(10.dp, Alignment.CenterHorizontally), Alignment.CenterVertically) {
        val color = if (!on) Faint else if (strong) Color.Black else Ink
        if (icon != null) Icon(icon, 20.dp, color)
        Words(text, 15.sp, color, bold = strong)
    }

/** One of several, as in the desktop's panels. */
@Composable
fun <T> Choice(all: List<Pair<T, String>>, now: T, modifier: Modifier = Modifier, pick: (T) -> Unit) =
    Row(modifier, Arrangement.spacedBy(4.dp)) {
        for ((value, name) in all) Box(Modifier.heightIn(min = 44.dp).semantics { selected = value == now }
            .touch(label = name, rest = if (value == now) Lifted else Color.Transparent) { pick(value) }.padding(horizontal = 16.dp, vertical = 12.dp), Alignment.Center) {
            Words(name, 15.sp, if (value == now) Ink else Soft)
        }
    }

@Composable
fun Field(value: String, hint: String, modifier: Modifier = Modifier, keys: KeyboardOptions = KeyboardOptions.Default, done: () -> Unit = {}, change: (String) -> Unit) =
    BasicTextField(value, change, modifier.semantics { contentDescription = hint }, singleLine = true, textStyle = TextStyle(Ink, 17.sp), cursorBrush = SolidColor(Ink), keyboardOptions = keys,
        keyboardActions = KeyboardActions { done() }, decorationBox = { inner ->
            Box(Modifier.background(Raised, RoundedCornerShape(12.dp)).padding(16.dp, 14.dp), Alignment.CenterStart) {
                if (value.isEmpty()) Words(hint, 17.sp, Faint)
                inner()
            }
        })

@Composable
fun Bar(part: Float, color: Color, modifier: Modifier = Modifier, height: Dp = 6.dp) = Canvas(modifier.height(height)) {
    val round = CornerRadius(size.height / 2)
    drawRoundRect(Lifted, cornerRadius = round)
    if (part > 0) drawRoundRect(color, size = Size((size.width * part.coerceIn(0f, 1f)).coerceAtLeast(size.height), size.height), cornerRadius = round)
}

/**
 * Follows one finger from where it lands, and says null once it is gone. In a list ([calm]) it has to move sideways or only tap:
 * up and down scrolls the list and must not change what the finger happened to land on.
 */
fun Modifier.finger(on: Boolean, calm: Boolean, at: (Offset?) -> Unit) = pointerInput(on, calm) {
    if (on) awaitEachGesture {
        val down = awaitFirstDown()
        if (calm) {
            val moved = awaitHorizontalTouchSlopOrCancellation(down.id) { change, _ -> change.consume() }
            if (moved == null) {
                currentEvent.changes.firstOrNull { it.id == down.id }?.takeIf { !it.pressed && !it.isConsumed }?.let { at(it.position); at(null) }
                return@awaitEachGesture
            }
            at(moved.position)
        } else at(down.position)
        while (true) {
            val next = awaitPointerEvent().changes.firstOrNull { it.id == down.id } ?: break
            if (!next.pressed) break
            at(next.position)
            next.consume()
        }
        at(null)
    }
}

/** A slider that is as wide as it looks and as high as a finger. */
@Composable
fun Slide(value: Float, label: String, modifier: Modifier = Modifier, on: Boolean = true, calm: Boolean = false, change: (Float) -> Unit) {
    var held by remember { mutableStateOf<Float?>(null) }
    var wide by remember { mutableStateOf(1) }
    val inset = with(androidx.compose.ui.platform.LocalDensity.current) { 12.dp.toPx() }
    val shown = held ?: value
    val send by rememberUpdatedState(change)
    Canvas(modifier.height(48.dp).semantics {
        contentDescription = label
        progressBarRangeInfo = ProgressBarRangeInfo(value, 0f..1f)
        setProgress { send(it.coerceIn(0f, 1f)); true }
    }.onSizeChanged { wide = it.width }.finger(on, calm) { p ->
        val next = p?.let { ((it.x - inset) / (wide - 2 * inset)).coerceIn(0f, 1f) }
        if (next != null && next != held) send(next)
        held = next
    }) {
        val edge = 12.dp.toPx(); val x = edge + (size.width - 2 * edge) * shown; val y = center.y; val thick = 5.dp.toPx()
        drawLine(Lifted, Offset(edge, y), Offset(size.width - edge, y), thick, StrokeCap.Round)
        if (shown > 0) drawLine(if (on) Ink else Faint, Offset(edge, y), Offset(x, y), thick, StrokeCap.Round)
        drawCircle(if (on) Ink else Faint, (if (held != null) 12 else 9).dp.toPx(), Offset(x, y))
    }
}

/** A ring as in the desktop's quick settings. Without a value it stays empty and says so. */
@Composable
fun Ring(name: String, percent: Double?, color: Color, below: String?, modifier: Modifier = Modifier) =
    Column(modifier, horizontalAlignment = Alignment.CenterHorizontally) {
        Box(Modifier.size(96.dp), Alignment.Center) {
            Canvas(Modifier.fillMaxSize().padding(5.dp)) {
                drawArc(Lifted, 0f, 360f, false, style = Stroke(9.dp.toPx()))
                if (percent != null && percent > 0) drawArc(color, -90f, (percent * 3.6).toFloat().coerceIn(4f, 360f), false, style = Stroke(9.dp.toPx(), cap = StrokeCap.Round))
            }
            Words(percent?.let { "${Math.round(it)}%" } ?: "–", 20.sp)
        }
        Spacer(Modifier.height(10.dp))
        Words(name, 14.sp)
        Spacer(Modifier.height(3.dp))
        Words(below ?: " ", 13.sp, Soft)
    }

/** Lines over time with a scale from zero. Missing values leave a gap. */
@Composable
fun Lines(lines: List<Pair<Color, List<Double?>>>, modifier: Modifier = Modifier, scale: Boolean = true) {
    val top = step(lines.flatMap { it.second }.filterNotNull().maxOrNull() ?: 0.0)
    Row(modifier) {
        if (scale) Column(Modifier.fillMaxHeight().width(38.dp), Arrangement.SpaceBetween) { for (i in 4 downTo 0) Words("${top * i / 4}", 12.sp, Soft) }
        Canvas(Modifier.weight(1f).fillMaxHeight().padding(vertical = if (scale) 7.dp else 0.dp)) {
            if (scale) for (i in 0..4) drawLine(if (i == 4) Lifted else Raised, Offset(0f, size.height * i / 4), Offset(size.width, size.height * i / 4), 1.dp.toPx())
            for ((color, values) in lines) {
                val path = Path(); var pen = false
                values.forEachIndexed { i, v ->
                    if (v == null) pen = false else {
                        val x = if (values.size < 2) 0f else size.width * i / (values.size - 1); val y = size.height * (1 - v / top).toFloat()
                        if (pen) path.lineTo(x, y) else path.moveTo(x, y)
                        pen = true
                    }
                }
                drawPath(path, color, style = Stroke(2.dp.toPx(), join = StrokeJoin.Round, cap = StrokeCap.Round))
            }
        }
    }
}

/** A round number above the highest value that divides by four. */
fun step(most: Double): Int = listOf(20, 40, 60, 80, 120, 160, 200, 240, 320, 400, 600, 800).firstOrNull { it >= most } ?: ((most / 400).toInt() + 1) * 400

fun size(bytes: Double) = if (bytes >= 1L shl 40) "%.1f TB".format(bytes / (1L shl 40)) else if (bytes >= 1L shl 30) "%.1f GB".format(bytes / (1L shl 30)) else "%.0f MB".format(bytes / (1L shl 20))
fun time(seconds: Long) = when {
    seconds < 60 -> "under 1 min"
    seconds < 3600 -> "${seconds / 60} min"
    else -> "${seconds / 3600} h ${seconds / 60 % 60} min"
}
fun clock(ms: Long) = (ms.coerceAtLeast(0) / 1000).let { if (it >= 3600) "%d:%02d:%02d".format(it / 3600, it / 60 % 60, it % 60) else "%d:%02d".format(it / 60, it % 60) }
fun ago(ms: Long): String = when (val days = ms / 86_400_000) {
    0L -> if (ms < 180_000) "Now" else if (ms < 3_600_000) "${ms / 60_000} min ago" else "${ms / 3_600_000} h ago"
    1L -> "1 day ago"
    else -> "$days days ago"
}
