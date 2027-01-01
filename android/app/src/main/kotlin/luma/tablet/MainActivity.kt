package luma.tablet

import android.content.Intent
import android.content.IntentFilter
import android.os.BatteryManager
import android.os.Bundle
import android.os.SystemClock
import android.provider.Settings
import android.view.MotionEvent
import android.view.WindowManager
import androidx.activity.ComponentActivity
import androidx.activity.compose.BackHandler
import androidx.activity.compose.setContent
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.*
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.WindowInsetsControllerCompat
import kotlinx.coroutines.delay
import luma.link.*
import java.time.format.DateTimeFormatter

enum class Tab(val title: String, val icon: String) {
    Home("Home", "home"), Deck("Deck", "layout-grid"), Games("Games", "device-gamepad-2"), Lights("Lights", "bulb"), Ai("Luma AI", "sparkles"), Activity("Activity", "activity"), Server("Server", "server"), Apps("Apps", "apps"), Settings("Settings", "settings")
}

/**
 * Dim still takes touches, so a deck button works with one touch. Show is the running game's picture or the PC's desktop,
 * Rest only a clock. There the first touch only ends it.
 */
enum class Quiet { No, Dim, Show, Rest }

private const val HOUR = 3_600_000L
/** What to do after [still] milliseconds without a touch, when [limit] are allowed. A running game keeps its picture. */
fun quiet(still: Long, limit: Long, picture: Boolean, subject: Boolean, game: Boolean): Quiet = when {
    limit == 0L || still < limit -> Quiet.No
    picture && subject && (game || still < maxOf(limit * 2, HOUR)) -> Quiet.Show
    !picture && still < limit * 2 -> Quiet.Dim
    else -> Quiet.Rest
}

class MainActivity : ComponentActivity() {
    private var touched = 0L
    private var swallow = false
    private var quiet by mutableStateOf(Quiet.No)
    private var tab by mutableStateOf(Tab.Home)
    private val hub get() = (application as App).hub

    override fun onCreate(saved: Bundle?) {
        super.onCreate(saved)
        WindowCompat.setDecorFitsSystemWindows(window, false)
        touched = SystemClock.elapsedRealtime()
        tab = saved?.getString("tab")?.let { name -> Tab.entries.find { it.name == name } } ?: Tab.Home
        setContent {
            WithIcons {
                LaunchedEffect(Unit) { while (true) { settle(); delay(1000) } }
                BackHandler { tab = Tab.Home }
                Everything(hub, tab, quiet) { tab = it }
            }
        }
    }

    override fun onSaveInstanceState(out: Bundle) { super.onSaveInstanceState(out); out.putString("tab", tab.name) }
    override fun onNewIntent(intent: Intent) { super.onNewIntent(intent); if (intent.hasCategory(Intent.CATEGORY_HOME)) tab = Tab.Home }
    override fun onStart() { super.onStart(); alive(); hub.show(true) }
    override fun onStop() { hub.show(false); super.onStop() }

    override fun onWindowFocusChanged(focus: Boolean) {
        super.onWindowFocusChanged(focus)
        if (focus) WindowCompat.getInsetsController(window, window.decorView).run {
            systemBarsBehavior = WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
            hide(WindowInsetsCompat.Type.systemBars())
        }
    }

    private fun alive() { touched = SystemClock.elapsedRealtime(); hub.touched(); settle() }

    override fun dispatchTouchEvent(event: MotionEvent): Boolean {
        if (event.actionMasked == MotionEvent.ACTION_DOWN) swallow = quiet == Quiet.Rest || quiet == Quiet.Show
        alive()
        return swallow || super.dispatchTouchEvent(event)
    }
    // Keys as well.
    override fun onUserInteraction() { super.onUserInteraction(); alive() }

    private fun settle() {
        val options = hub.options
        val still = SystemClock.elapsedRealtime() - touched
        val state = hub.live
        val next = quiet(still, options.dim * 60_000L, options.picture, state != null || hub.desktop.picture != null, gameName(state) != null)
        quiet = next
        val light = when (next) { Quiet.No -> WindowManager.LayoutParams.BRIGHTNESS_OVERRIDE_NONE; Quiet.Dim -> .08f; Quiet.Rest -> .01f
            // Bright enough to see from the desk, and never brighter than the tablet was.
            Quiet.Show -> (Settings.System.getInt(contentResolver, Settings.System.SCREEN_BRIGHTNESS, 128) / 255f).coerceIn(.05f, .4f) }
        if (window.attributes.screenBrightness != light) window.attributes = window.attributes.apply { screenBrightness = light }
        val plugged = registerReceiver(null, IntentFilter(Intent.ACTION_BATTERY_CHANGED))?.getIntExtra(BatteryManager.EXTRA_PLUGGED, 0) != 0
        val keep = plugged && options.awake
        if (keep != (window.attributes.flags and WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON != 0))
            if (keep) window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON) else window.clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
    }
}

/** Small steps around the middle, one a minute, so that no edge stays on the same points of the screen. */
fun shift(minute: Long): Pair<Int, Int> = listOf(0 to 0, 2 to 1, 4 to 2, 3 to 4, 1 to 3, -1 to 4, -3 to 3, -4 to 1, -2 to 0, -4 to -2, -2 to -4, 0 to -2, 2 to -4, 4 to -2)[(minute % 14).toInt()]

@Composable
fun Everything(hub: Hub, tab: Tab, quiet: Quiet, go: (Tab) -> Unit) = Box(Modifier.fillMaxSize().background(Ground)) {
    val minute = ticking(60_000) / 60_000
    if (quiet == Quiet.Rest) return@Box Rest(hub, minute)
    if (quiet == Quiet.Show) {
        Showcase(hub, minute)
        return@Box Alerts(hub, Modifier.align(Alignment.TopCenter).padding(top = 28.dp))
    }
    val (x, y) = shift(minute)
    Box(Modifier.fillMaxSize().padding(20.dp).offset(x.dp, y.dp)) {
        if (hub.pairing == null) {
            if (tab == Tab.Apps) TabletApps() else PairScreen(hub)
            // As the home screen the way out has to exist before pairing as well.
            Box(Modifier.align(Alignment.TopEnd)) { Push(if (tab == Tab.Apps) "Back" else "Tablet apps", icon = if (tab == Tab.Apps) "chevron-left" else "apps") { go(if (tab == Tab.Apps) Tab.Home else Tab.Apps) } }
        } else Row(Modifier.fillMaxSize(), Arrangement.spacedBy(20.dp)) {
            Column(Modifier.width(84.dp).fillMaxHeight()) {
                Column(Modifier.weight(1f).verticalScroll(rememberScrollState()), Arrangement.spacedBy(3.dp)) { for (t in Tab.entries) if ((t != Tab.Server || hub.house != null) && (t != Tab.Lights || "lighting" in hub.scopes)) Column(Modifier.fillMaxWidth().height(56.dp).semantics { selected = t == tab; contentDescription = t.title }.touch(label = t.title, rest = if (t == tab) Raised else Ground) { go(t) },
                    Arrangement.Center, Alignment.CenterHorizontally) {
                    Icon(t.icon, 24.dp, if (t == tab) Ink else Soft); Spacer(Modifier.height(4.dp)); Words(t.title, 12.sp, if (t == tab) Ink else Soft)
                } }
                Power(hub)
            }
            Box(Modifier.weight(1f).fillMaxHeight()) {
                when (tab) {
                    Tab.Home -> Home(hub, go)
                    Tab.Deck -> DeckScreen(hub)
                    Tab.Games -> Games(hub)
                    Tab.Lights -> LightsScreen(hub)
                    Tab.Ai -> AssistantScreen(hub)
                    Tab.Activity -> ActivityScreen(hub)
                    Tab.Server -> HouseScreen(hub)
                    Tab.Apps -> TabletApps()
                    Tab.Settings -> SettingsScreen(hub)
                }
            }
        }
        if (hub.sleepy) Over("Put the PC to sleep?", "Programs stay open. Wake PC brings it back.") {
            Push("Cancel", Modifier.weight(1f)) { hub.sleepy = false }
            Push("Sleep", Modifier.weight(1f), "moon", strong = true) { hub.sleepPc() }
        }
        if (hub.pairing != null && hub.asking) Box(Modifier.fillMaxSize().touch(label = "Behind") { }.background(Ground.copy(alpha = .75f)), Alignment.Center) { Card(pad = 32.dp) { Asking(hub) } }
        Alerts(hub, Modifier.align(Alignment.BottomCenter).padding(bottom = 12.dp))
        hub.note?.let { note ->
            LaunchedEffect(note) { delay(5000); if (hub.note == note) hub.note = null }
            Row(Modifier.align(Alignment.BottomCenter).padding(bottom = 12.dp).widthIn(max = 720.dp).touch(label = "Close", rest = Lifted) { hub.note = null }.padding(20.dp, 14.dp), Arrangement.spacedBy(12.dp), Alignment.CenterVertically) {
                Icon(if (note.good) "check" else "alert-triangle", 20.dp, if (note.good) Good else Bad); Words(note.text, 15.sp, lines = 3)
            }
        }
    }
}

/** Stays until somebody touches it or it is over, so that it is still there after a long game. */
@Composable
private fun Alerts(hub: Hub, modifier: Modifier) {
    val all = hub.alerts
    if (all.isEmpty()) return
    Row(modifier.widthIn(max = 720.dp).touch(label = "Put away", rest = Lifted) { hub.putAway() }.padding(20.dp, 14.dp), Arrangement.spacedBy(14.dp), Alignment.CenterVertically) {
        Icon("alert-triangle", 22.dp, Orange)
        Column(Modifier.weight(1f, false)) {
            for (a in all.take(3)) { Words(a["title"].text ?: "", 15.sp); Words(a["text"].text ?: "", 14.sp, Soft, lines = 2) }
        }
        Icon("x", 18.dp, Faint)
    }
}

/** Always in the same corner: sleep while the PC is on, wake while it is not. */
@Composable
private fun Power(hub: Hub) {
    val online = hub.seen.status == Status.Online
    val text = if (online) "Sleep PC" else if (hub.waking != 0L) "Waking" else "Wake PC"
    val on = if (online) simple.last() !in hub.busy else hub.waking == 0L && hub.pairing?.mac != null && hub.seen.status != Status.Refused
    Column(Modifier.fillMaxWidth().height(76.dp).semantics { contentDescription = text }.touch(on, text, rest = if (!online && on) Raised else Ground) { if (online) hub.sleepy = true else hub.wakePc() },
        Arrangement.Center, Alignment.CenterHorizontally) {
        val color = if (!on) Faint else if (online) Soft else Ink
        Icon(if (online) "moon" else "power", 26.dp, color); Spacer(Modifier.height(6.dp)); Words(text, 12.sp, color)
    }
}

/** A question above everything else. */
@Composable
private fun Over(title: String, text: String, answers: @Composable RowScope.() -> Unit) = Box(Modifier.fillMaxSize().touch(label = "Behind") { }.background(Ground.copy(alpha = .75f)), Alignment.Center) {
    Card(Modifier.width(460.dp), pad = 28.dp) {
        Words(title, 22.sp); Spacer(Modifier.height(8.dp)); Words(text, 15.sp, Soft, lines = 2); Spacer(Modifier.height(24.dp))
        Row(Modifier.fillMaxWidth(), Arrangement.spacedBy(12.dp), content = answers)
    }
}

/** What is left at night: few points of light, and never for long in the same place. */
@Composable
private fun Rest(hub: Hub, minute: Long) = BoxWithConstraints(Modifier.fillMaxSize()) {
    val state = hub.seen.state.takeIf { hub.seen.status == Status.Online }
    val x = (minute * 37 % 100).toInt() / 100f; val y = (minute * 61 % 100).toInt() / 100f
    Column(Modifier.offset((maxWidth - 420.dp) * x, (maxHeight - 220.dp) * y).width(420.dp).padding(20.dp), horizontalAlignment = Alignment.CenterHorizontally) {
        Words(moment(minute * 60_000).format(DateTimeFormatter.ofPattern("HH:mm")), 84.sp, Soft)
        val line = gameName(state)?.let { name -> name + (state["play"]["fps"].number?.let { "  ${Math.round(it)} fps" } ?: "") }
            ?: state["media"].takeIf { it["playing"].flag }?.let { listOfNotNull(it["title"].text, it["artist"].text).joinToString(" · ") }
        if (line != null) Words(line, 17.sp, Faint, align = TextAlign.Center)
    }
}
