package luma.tablet

import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.grid.GridCells
import androidx.compose.foundation.lazy.grid.LazyVerticalGrid
import androidx.compose.foundation.lazy.grid.items
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import luma.link.*

@Composable
fun Games(hub: Hub) = Column(Modifier.fillMaxSize(), Arrangement.spacedBy(16.dp)) {
    var search by remember { mutableStateOf("") }
    val all = hub.games
    Row(Modifier.fillMaxWidth(), Arrangement.spacedBy(16.dp), Alignment.CenterVertically) {
        Words("Games", 22.sp, modifier = Modifier.weight(1f).padding(start = 6.dp))
        Field(search, "Search", Modifier.width(300.dp)) { search = it }
    }
    val shown = all.orEmpty().filter { it.label.contains(search.trim(), true) }
    if (shown.isEmpty()) return@Column Words(when {
        all == null -> "The games appear once the PC is connected."
        all.isEmpty() -> "Luma found no installed Steam games on the PC."
        else -> "Nothing found."
    }, 16.sp, Soft, Modifier.padding(6.dp))
    val running = gameName(hub.seen.state.takeIf { hub.seen.status == Status.Online })
    LazyVerticalGrid(GridCells.Adaptive(150.dp), Modifier.weight(1f).imePadding(), verticalArrangement = Arrangement.spacedBy(14.dp), horizontalArrangement = Arrangement.spacedBy(14.dp)) {
        items(shown, { it.id!! }) { game ->
            val works = works(game, hub.seen, hub.scopes)
            val busy = game in hub.busy
            val cover by produceState(hub.covers.ready(game.id!!), game.id, hub.options.covers) { if (value == null && hub.options.covers) value = hub.covers.get(game.id) }
            Column(Modifier.touch(works && !busy, "Start ${game.label}", RoundedCornerShape(14.dp), Panel) { hub.press(game) }.alpha(if (works && !busy) 1f else .45f)) {
                Box(Modifier.fillMaxWidth().aspectRatio(2 / 3f).background(Raised), Alignment.Center) {
                    val picture = cover
                    if (picture != null) Image(picture, null, Modifier.fillMaxSize(), contentScale = ContentScale.Crop)
                    else Words(game.label, 17.sp, Soft, Modifier.padding(12.dp), lines = 4, align = TextAlign.Center)
                    val state = if (busy) "Asking the PC" else if (running.equals(game.label, true)) "Running" else null
                    if (state != null) Box(Modifier.align(Alignment.BottomCenter).fillMaxWidth().background(Color(0xCC000000)).padding(8.dp), Alignment.Center) { Words(state, 13.sp) }
                }
                Words(game.label, 14.sp, modifier = Modifier.padding(10.dp))
            }
        }
    }
}
