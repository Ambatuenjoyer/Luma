package luma.tablet

import androidx.activity.compose.BackHandler
import androidx.compose.animation.animateColorAsState
import androidx.compose.foundation.*
import androidx.compose.foundation.gestures.detectDragGestures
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
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.semantics.*
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.*
import androidx.compose.ui.zIndex
import luma.link.*

private val square = RoundedCornerShape(16.dp)

/** What a button says about itself: waiting, confirmed by the PC, active on the PC, or not possible now. */
@Composable
fun DeckButton(hub: Hub, key: Key, modifier: Modifier, small: Boolean = false) {
    val seen = hub.seen
    val works = works(key, seen, hub.scopes)
    val lit = works && active(key, seen.state)
    val busy = key in hub.busy
    val done = key in hub.done
    val color by animateColorAsState(if (lit) Ink else Raised, label = "lit")
    val ink = if (lit) Color.Black else if (works) Ink else Faint
    val icon = when {
        done -> "check"
        key.op == "media.toggle" && key.icon == "player-play" && lit -> "player-pause"
        else -> key.icon
    }
    Column(modifier.semantics(mergeDescendants = true) { selected = lit; stateDescription = if (busy) "Waiting" else if (done) "Done" else "" }
        .touch(works && !busy, key.label, square, color) { hub.press(key) }.graphicsLayer { alpha = if (busy) .45f else 1f }.padding(8.dp), Arrangement.Center, Alignment.CenterHorizontally) {
        Icon(icon, if (small) 26.dp else 40.dp, ink)
        Spacer(Modifier.height(if (small) 6.dp else 12.dp))
        Words(key.label, if (small) 13.sp else 16.sp, ink, lines = if (small) 1 else 2, align = TextAlign.Center)
    }
}

@Composable
fun DeckScreen(hub: Hub) {
    val deck = hub.deck ?: Deck(5, 3, listOf(Page("Main", emptyList())))
    var page by remember { mutableIntStateOf(0) }
    var editing by remember { mutableStateOf(false) }
    var place by remember { mutableStateOf<Int?>(null) }
    if (page >= deck.pages.size) page = deck.pages.size - 1
    BackHandler(editing) { if (place != null) place = null else editing = false }

    place?.let { at -> KeyEditor(hub, deck.at(page, at), { place = null }) { hub.save(deck.put(page, at, it)); place = null }; return }

    Column(Modifier.fillMaxSize(), Arrangement.spacedBy(16.dp)) {
        Row(Modifier.fillMaxWidth(), Arrangement.spacedBy(8.dp), Alignment.CenterVertically) {
            Row(Modifier.weight(1f).horizontalScroll(rememberScrollState()), verticalAlignment = Alignment.CenterVertically) {
                if (editing) Field(deck.pages[page].name, "Name of this page", Modifier.width(220.dp)) { hub.save(deck.rename(page, it.take(24))) }
                if (deck.pages.size > 1) Choice(deck.pages.mapIndexed { i, p -> i to p.name.ifEmpty { "Page ${i + 1}" } }, page) { page = it }
                else if (!editing) Words("Stream deck", 22.sp, modifier = Modifier.padding(start = 6.dp))
            }
            if (editing) {
                Choice(listOf((4 to 2) to "4 × 2", (5 to 3) to "5 × 3", (6 to 4) to "6 × 4"), deck.columns to deck.rows) { (c, r) -> hub.save(deck.resize(c, r)) }
                Push("Page", icon = "plus") { hub.save(deck.addPage()); page = deck.pages.size }
                if (deck.pages.size > 1) Push("Page", icon = "trash", on = deck.pages[page].keys.all { it == null }) { hub.save(deck.removePage(page)) }
            }
            Push(if (editing) "Done" else "Edit", icon = if (editing) "check" else "pencil", strong = editing) { editing = !editing }
        }
        if (editing) Words("Touch a place to fill or change it. Drag a button to move it. A page can be removed once it is empty.", 14.sp, Soft, Modifier.padding(horizontal = 6.dp))
        Grid(hub, deck, page, editing, Modifier.weight(1f).fillMaxWidth()) { place = it }
    }
}

@Composable
private fun Grid(hub: Hub, deck: Deck, page: Int, editing: Boolean, modifier: Modifier, edit: (Int) -> Unit) = BoxWithConstraints(modifier) {
    val gap = 14.dp
    val wide = (maxWidth - gap * (deck.columns - 1)) / deck.columns
    val high = (maxHeight - gap * (deck.rows - 1)) / deck.rows
    val step = with(LocalDensity.current) { Offset((wide + gap).toPx(), (high + gap).toPx()) }
    var from by remember { mutableStateOf<Int?>(null) }
    var moved by remember { mutableStateOf(Offset.Zero) }
    // The place under the middle of the dragged button.
    fun target(at: Int): Int {
        val x = (at % deck.columns + moved.x / step.x).let { Math.round(it) }.coerceIn(0, deck.columns - 1)
        val y = (at / deck.columns + moved.y / step.y).let { Math.round(it) }.coerceIn(0, deck.rows - 1)
        return y * deck.columns + x
    }
    for (at in 0 until deck.size) key(page, at) {
        val key = deck.at(page, at)
        val here = Modifier.offset((wide + gap) * (at % deck.columns), (high + gap) * (at / deck.columns)).size(wide, high)
        when {
            !editing -> if (key != null) DeckButton(hub, key, here)
            else -> {
                val held = from == at
                val aim = from?.let { it != at && target(it) == at } == true
                val latest by rememberUpdatedState(deck)
                Column(here.zIndex(if (held) 1f else 0f)
                    .graphicsLayer { if (held) { translationX = moved.x; translationY = moved.y; scaleX = 1.05f; scaleY = 1.05f } }
                    .then(if (key == null) Modifier else Modifier.pointerInput(page, at) {
                        detectDragGestures(onDragStart = { from = at; moved = Offset.Zero }, onDragCancel = { from = null },
                            onDragEnd = { val to = target(at); from = null; if (to != at) hub.save(latest.move(page, at, to)) }) { change, by -> change.consume(); moved += by }
                    })
                    .border(1.dp, if (aim) Ink else if (key == null) Lifted else Color.Transparent, square)
                    .semantics { if (key == null) contentDescription = "Empty place" }
                    .touch(label = key?.label ?: "Empty place", shape = square, rest = if (key == null) Color.Transparent else Raised) { edit(at) }.padding(8.dp),
                    Arrangement.Center, Alignment.CenterHorizontally) {
                    if (key == null) Icon("plus", 26.dp, Faint) else {
                        Icon(key.icon, 40.dp); Spacer(Modifier.height(12.dp)); Words(key.label, 16.sp, lines = 2, align = TextAlign.Center)
                    }
                }
            }
        }
    }
}

@Composable
private fun KeyEditor(hub: Hub, old: Key?, back: () -> Unit, save: (Key?) -> Unit) {
    var key by remember { mutableStateOf(old) }
    var search by remember { mutableStateOf("") }
    val state = hub.seen.state
    val groups = listOf(
        "Media and PC" to simple, "Displays" to profiles(state), "Lights" to scenes(state), "Sound outputs" to outputs(state),
        "Hotkeys" to hotkeys(state), "Programs" to programs(state), "Scripts" to hub.scripts, "Games" to hub.games.orEmpty(),
    ).map { (name, keys) -> name to keys.filter { allowed(it, hub.scopes) && it.label.contains(search.trim(), true) } }.filter { it.second.isNotEmpty() }

    Column(Modifier.fillMaxSize().imePadding(), Arrangement.spacedBy(16.dp)) {
        Row(Modifier.fillMaxWidth(), Arrangement.spacedBy(8.dp), Alignment.CenterVertically) {
            Round("chevron-left", "Back", act = back)
            Words(if (old == null) "New button" else "Change button", 22.sp, modifier = Modifier.weight(1f))
            if (old != null) Push("Remove", icon = "trash") { save(null) }
            Push("Save", icon = "check", strong = true, on = key != null) { save(key) }
        }
        Row(Modifier.weight(1f), Arrangement.spacedBy(16.dp)) {
            Card(Modifier.weight(1f).fillMaxHeight(), "What it does") {
                Field(search, "Search", Modifier.fillMaxWidth()) { search = it }
                Spacer(Modifier.height(10.dp))
                Column(Modifier.weight(1f).verticalScroll(rememberScrollState())) {
                    if (groups.isEmpty()) Words("Nothing found.", 15.sp, Soft, Modifier.padding(12.dp))
                    for ((name, keys) in groups) {
                        Words(name, 13.sp, Soft, Modifier.padding(12.dp, 14.dp, 12.dp, 6.dp))
                        for (k in keys) {
                            val mine = key?.command == k.command
                            Row(Modifier.fillMaxWidth().heightIn(min = 48.dp).semantics { selected = mine }.touch(label = k.label, rest = if (mine) Lifted else Color.Transparent) { key = k }.padding(12.dp),
                                Arrangement.spacedBy(14.dp), Alignment.CenterVertically) { Icon(k.icon, 22.dp); Words(k.label, 16.sp) }
                        }
                    }
                    if (state["hotkeys"].items.isEmpty() && search.isEmpty()) Words("For hotkeys such as Ctrl+Shift+M: save them on the PC, in Luma's settings under Tablet and phone, Hotkeys.", 14.sp, Soft, Modifier.padding(12.dp), lines = 3)
                    if (hub.games == null) Words("Games and programs appear while the PC is connected.", 14.sp, Soft, Modifier.padding(12.dp), lines = 2)
                }
            }
            Card(Modifier.weight(1f).fillMaxHeight(), "How it looks") {
                val now = key
                if (now == null) Words("Choose on the left what the button does.", 15.sp, Soft, lines = 2) else {
                    Field(now.label, "Label", Modifier.fillMaxWidth()) { key = now.copy(label = it.take(40)) }
                    Spacer(Modifier.height(14.dp))
                    LazyVerticalGrid(GridCells.Adaptive(60.dp), Modifier.weight(1f)) {
                        items(choices + listOf(now.icon).filter { it !in choices }) { name ->
                            Box(Modifier.aspectRatio(1f).padding(3.dp).semantics { selected = name == now.icon }.touch(label = name, rest = if (name == now.icon) Lifted else Color.Transparent) { key = now.copy(icon = name) }, Alignment.Center) { Icon(name, 26.dp) }
                        }
                    }
                }
            }
        }
    }
}
