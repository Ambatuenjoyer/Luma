package luma.tablet

import android.app.Application
import android.graphics.Bitmap
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.runtime.*
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.test.*
import androidx.compose.ui.test.junit4.createAndroidComposeRule
import androidx.test.core.app.ApplicationProvider
import kotlinx.serialization.json.*
import luma.link.*
import org.junit.Assert.*
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import org.robolectric.annotation.GraphicsMode
import java.io.File

private object Plain : Vault { override fun close(text: String) = text; override fun open(text: String) = text }

/** Every screen at the size of a Galaxy Tab S4, with sample data. The pictures land in build/screens. */
@RunWith(RobolectricTestRunner::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = [29], qualifiers = "w1138dp-h712dp-land-360dpi", application = Application::class)
class ScreensTest {
    @get:Rule val rule = createAndroidComposeRule<androidx.activity.ComponentActivity>()
    private val now = 1_798_711_800_000L
    private val hub get() = Hub(ApplicationProvider.getApplicationContext(), Store(ApplicationProvider.getApplicationContext(), Plain))

    private val state = Json.parseToJsonElement("""{
        "host":{"name":"Sample PC"},"uptime":15000,"game":"sample.exe","foreground":"firefox","outputs_at":1,
        "modules":{"agent":"ready","frames":"ready"},
        "hardware":{"at":$now,"cpu":{"percent":34.2,"temperature":null},"memory":{"used":15400000000,"total":34000000000},
          "gpu":{"percent":91,"temperature":68,"memory_used":7900000000,"memory_total":12800000000}},
        "volume":{"level":66,"muted":false},
        "media":{"title":"Sample song","artist":"Sample artist","album":"Sample album","playing":true,"position_ms":61000,"duration_ms":215000,"position_at":${now - 20000},"can_next":true,"can_previous":true},
        "display":{"active":"Desk Gaming","profiles":[{"name":"Desk Gaming"},{"name":"TV Gaming"}]},
        "audio":{"defaults":{"multimedia":"a"},"devices":[{"available":true,"output":{"id":"a","name":"Headphones"}}]},
        "lighting":{"scene":"s1","dirty":false,"scenes":[{"id":"s1","name":"Movie night"},{"id":"s2","name":"Focus"}]},"allowed":["editor"],"hotkeys":[{"id":"Ctrl-Shift-M","name":"Mute Discord","keys":"Ctrl+Shift+M"}],
        "play":{"name":"Sample game","since":${now - 5000000},"fps":121,"average":118,"low":84,"recent":[${(0..40).joinToString { """{"fps":${115 + it * 7 % 13},"low":${80 + it * 5 % 9}}""" }}]}
    }""")
    private val report = Json.parseToJsonElement("""{
        "now":{"apps":[{"title":"Sample game","cpu":22.4,"gpu":91,"memory":7300000000},{"title":"Firefox","cpu":3.1,"gpu":2,"memory":2100000000},{"title":"Discord","cpu":1,"gpu":null,"memory":480000000}]},
        "unusual":[{"title":"Firefox","text":"Uses 9.1 GB of memory, usually 2.3 GB","open":true,"until":$now},{"title":"Second game","text":"Runs at 64 fps, usually 118","open":false,"until":${now - 90000000}}],
        "daily":[{"day":"2026-12-25","seconds":21000,"games":9000},{"day":"2026-12-26","seconds":30000,"games":22000},{"day":"2026-12-27","seconds":9000,"games":0},{"day":"2026-12-28","seconds":0,"games":0},{"day":"2026-12-29","seconds":26000,"games":4000},{"day":"2026-12-30","seconds":18000,"games":18000},{"day":"2026-12-31","seconds":12000,"games":5000}],
        "apps":[{"title":"Sample game","seconds":51000,"game":true},{"title":"Firefox","seconds":32000,"game":false},{"title":"Discord","seconds":4000,"game":false}],
        "game":"a","games":[{"app":"a","title":"Sample game","seconds":51000,"last":$now,"fps":118},{"app":"b","title":"A game with a rather long name in the list","seconds":7200,"last":${now - 260000000},"fps":null}],
        "plays":[{"start":${now - 5000000},"seconds":5000,"typical":121,"low":84,"temperature":68},{"start":${now - 100000000},"seconds":9000,"typical":64,"low":31,"temperature":84},{"start":${now - 200000000},"seconds":900,"typical":null,"low":null,"temperature":null}],
        "frames":[${(0..90).joinToString { """{"fps":${if (it in 55..62) 80 else 112 + it * 7 % 17},"low":${if (it in 55..62) 52 else 76 + it * 5 % 12}}""" }}],"fps":"ready"
    }""")
    private val history = Json.parseToJsonElement("""{"known":400,"unit":"month","now":{"seconds":4700000,"games":2400000},"before":{"seconds":4100000,"games":1},
        "bars":[${(1..12).joinToString { """{"day":"2026-%02d-01","seconds":${300000 + it * 70000 % 260000},"games":${90000 + it * 50000 % 170000}}""".format(it) }}],
        "apps":[{"title":"Sample game","seconds":1900000,"before":710000},{"title":"Firefox","seconds":960000,"before":1400000},{"title":"Second game","seconds":0,"before":320000}],
        "findings":[{"title":"Graphics card","text":"Reaches 77°C under load, was 67°C","since":"2026-12-19","open":true},{"title":"Discord","text":"Uses 1.4 GB of memory in the background, was 610 MB","since":"2026-11-02","open":false}]}""")
    private val games = listOf("Sample game", "Second game", "A game with a rather long name in the list", "Another", "One more").mapIndexed { i, n -> Key(n, "device-gamepad-2", "game.launch", "steam-$i") }
    private val scopes = setOf("read", "apps", "media", "lighting", "display", "audio", "sleep")

    private fun paired(status: Status = Status.Online) = hub.run {
        store.pairing = Pairing("192.168.1.20", "tablet-1", "x", "y", this@ScreensTest.scopes, "Sample PC", "0123456789ab", "192.168.1.255")
        store.options = Options(covers = false)
        store.deck = Deck.first(this@ScreensTest.state, this@ScreensTest.scopes)
    }.let { hub.also { it.seen = Seen(status, state); it.games = games } }

    private fun picture(name: String, content: @Composable () -> Unit) {
        rule.mainClock.autoAdvance = false
        rule.setContent { WithIcons { CompositionLocalProvider(LocalNow provides { now }) { Box(Modifier.background(Ground)) { content() } } } }
        rule.mainClock.advanceTimeBy(500)
        snap(name)
    }
    private fun snap(name: String) {
        // Drawn without a GPU, as there is none.
        val view = rule.activity.window.decorView
        val image = Bitmap.createBitmap(view.width, view.height, Bitmap.Config.ARGB_8888)
        rule.runOnUiThread { view.draw(android.graphics.Canvas(image)) }
        File("build/screens").mkdirs()
        File("build/screens/$name.png").outputStream().use { image.compress(Bitmap.CompressFormat.PNG, 100, it) }
        assertTrue("$name is not empty", (0 until image.width step 7).any { x -> (0 until image.height step 7).any { y -> image.getPixel(x, y) and 0xFFFFFF > 0x808080 } })
    }

    @Test fun home() = picture("home") { Everything(paired(), Tab.Home, Quiet.No) {} }
    @Test fun homeAsleep() { picture("home-asleep") { Everything(paired(Status.Offline), Tab.Home, Quiet.No) {} }; rule.onAllNodesWithText("Wake PC").run { assertCountEquals(2); get(0).assertIsEnabled(); get(1).assertIsEnabled() }; rule.onNodeWithText("34%").assertDoesNotExist() }
    private fun away() = paired(Status.Offline).also { it.past = Past(now - 40_000_000, true, state, buildJsonObject { put("7", report); put("1", report) }) }
    @Test fun homeWithServer() {
        picture("home-away") { Everything(away(), Tab.Home, Quiet.No) {} }
        rule.onNodeWithText("Last seen", substring = true).assertExists()
        rule.onNodeWithText("34%").assertDoesNotExist()
    }
    @Test fun saysWhyThereIsNothing() {
        val hub = paired(Status.Offline)
        var tab by mutableStateOf(Tab.Home)
        hub.newer = 200
        picture("home-no-server") { Everything(hub, tab, Quiet.No) {} }
        rule.onNodeWithText("No access to Luma Server.", substring = true).assertExists()
        rule.onNodeWithText("A newer Luma is out").assertExists()
        hub.serverTrouble = "server_too_old"
        tab = Tab.Activity; rule.waitForIdle(); rule.mainClock.advanceTimeBy(500); snap("activity-no-server")
        rule.onNodeWithText("Luma Server needs an update", substring = true).assertExists()
        tab = Tab.Settings; rule.waitForIdle(); rule.mainClock.advanceTimeBy(500); snap("settings-newer")
        rule.onNodeWithText("Build 200 is out", substring = true).assertExists()
    }
    @Test fun buildNumbers() {
        assertEquals(168, newest("\uFEFF{\r\n \"build\":  168, \"version\": \"1.2-nightly.168\"}"))
        assertNull(newest("<html>")); assertNull(newest("{}"))
    }
    @Test fun activityWithServer() {
        picture("activity-away") { Everything(away(), Tab.Activity, Quiet.No) {} }
        rule.onNodeWithText("The PC is away", substring = true).assertExists()
        rule.onNodeWithText("Running when the PC was last seen").assertExists()
    }
    @Test fun alerts() {
        val hub = paired()
        hub.seen = Seen(Status.Online, JsonObject(state.jsonObject + ("activity" to Json.parseToJsonElement("""{"unusual":[
            {"id":4,"title":"Graphics card","text":"Graphics card at 84°C, usually 67°C","open":true},{"id":3,"title":"Drive D:","text":"Only 8.2 GB of 931.5 GB free","open":true},
            {"id":2,"title":"Firefox","text":"Uses 9.1 GB of memory, usually 2.3 GB","open":false}]}"""))))
        var quiet by mutableStateOf(Quiet.No)
        picture("alerts") { Everything(hub, Tab.Home, quiet) {} }
        rule.onNodeWithText("Drive D:").assertExists(); rule.onNodeWithText("Firefox").assertDoesNotExist()
        quiet = Quiet.Show; rule.waitForIdle(); rule.mainClock.advanceTimeBy(500)
        rule.onNodeWithText("Drive D:").assertExists()
        hub.putAway(); rule.waitForIdle(); rule.mainClock.advanceTimeBy(500)
        rule.onNodeWithText("Drive D:").assertDoesNotExist()
        assertEquals(4, hub.store.heard)
    }
    @Test fun keptDeck() {
        val hub = away().also { it.kept = now - 86_400_000 to it.deck!! }
        picture("settings-deck") { Everything(hub, Tab.Settings, Quiet.No) {} }
        rule.onNodeWithText("Use it").assertExists()
    }
    @Test @Config(sdk = [34]) fun managed() {
        val hub = away().also { it.hasServerForTest() }
        picture("settings-manage") { Everything(hub, Tab.Settings, Quiet.No) {} }
        rule.onNodeWithText("Set it up").assertExists()
        hub.inviting = true; rule.waitForIdle(); rule.mainClock.advanceTimeBy(500); snap("settings-manage-steps")
        rule.onNodeWithText("Open Android's page").assertExists()
    }
    @Test fun activityTimeline() {
        val day = 86_400_000L
        picture("activity-timeline") { ActivityScreen(paired(), Json.parseToJsonElement("""{"recap":{"seconds":131000,"games_seconds":62000,"before":{"seconds":112000},
            "daily":[${(0..6).joinToString { """{"day":"2026-12-${21 + it}","seconds":${9000 + it * 3000},"games":${it * 1800}}""" }}],
            "changed":[{"title":"Sample game","fps":81,"was":118,"slower":true,"since":"graphics driver 566.36"}],"crashes":2,"power_losses":1,
            "games":[{"title":"Sample game","seconds":51000,"fps":84,"usual":118}],"apps":[{"title":"Firefox","seconds":34800}]},
            "timeline":[{"at":${now - day},"kind":"game","title":"Sample game","text":"2 h 5 min, 82 fps"},{"at":${now - 2 * day},"kind":"crash","title":"Sample game","text":"Crashed in nvwgf2umx.dll"},
            {"at":${now - 3 * day},"kind":"driver","title":"NVIDIA GeForce RTX 4070 Ti","text":"Updated to 566.36, was 561.09"}]}"""), 4) }
        rule.onNodeWithText("2 crashes").assertExists(); rule.onNodeWithText("Crashed in nvwgf2umx.dll").assertExists()
    }
    @Test fun house() {
        val hub = away(); val tb = 1L shl 40
        fun drive(name: String, kind: String, t: Int?, used: Double?, total: Double?, ok: Boolean = true) =
            """{"name":"$name","kind":"$kind","ok":$ok,"temperature":$t,"hot":${(t ?: 0) >= 45},"asleep":${t == null},"used":${used?.times(tb)},"total":${total?.times(tb)}}"""
        hub.house = Json.parseToJsonElement("""{"at":$now,"unraid":{"state":"STARTED","used":${9.4 * tb},"total":${14.5 * tb},"check":37.0,"drives":[
            ${drive("parity", "PARITY", 46, null, null)},${drive("disk1", "DATA", 34, 5.1, 7.3)},${drive("disk2", "DATA", null, 4.3, 7.3)},${drive("disk3", "DATA", 33, 1.0, 3.6, false)},${drive("cache", "CACHE", 41, .3, .9)}],
            "containers":[{"name":"backup","running":false,"text":"Exited (0) 3 days ago"},{"name":"luma-server","running":true,"text":"Up 2 days (healthy)"},{"name":"plex","running":true,"text":"Up 9 days"}]},
            "services":[{"name":"Router","up":true,"ms":2,"since":${now - 9_000_000_000},"away":0,"outages":0},{"name":"Home Assistant","up":false,"ms":null,"since":${now - 4_000_000},"away":4000,"outages":1},
            {"name":"Plex","up":true,"ms":14,"since":${now - 90_000_000},"away":780,"outages":1}]}""")
        picture("house") { Everything(hub, Tab.Server, Quiet.No) {} }
        rule.onNodeWithText("2 of 3 running", substring = true).assertExists()
        rule.onNodeWithText("Has not answered for", substring = true).assertExists()
    }
    private val shelf = """{"id":"1F:80:C5:32:32:36:72:4E","name":"Schranklampe","online":true,"usb":false,"own":true,"busy":"","on":true,"brightness":70,"color":"#FF8000","kelvin":0,"ambient":false,"effect":"","effect_name":""}"""
    private val ceiling = """{"id":"2A:11:C5:32:32:36:72:4F","name":"Deckenlicht","online":true,"usb":false,"own":true,"busy":"","on":true,"brightness":55,"color":"#FFFFFF","kelvin":0,"ambient":false,"effect":"html:a","effect_name":"Aurora"}"""
    private val keys = """{"id":"usb:apex","name":"Apex Pro TKL","online":true,"usb":true,"own":true,"busy":"SignalRGB","on":true,"brightness":100,"color":"#0000FF","kelvin":0,"ambient":true,"effect":"","effect_name":""}"""
    private val hass = Json.parseToJsonElement("""{"at":$now,"scenes":[{"id":"scene.night","name":"Good night"}],"lights":[
        {"id":"light.h61b5","name":"H61B5","names":["2A:11:C5:32:32:36:72:4F"],"online":true,"on":true,"brightness":55,"color":"#FFFFFF","kelvin":null,"dims":true,"colors":true,"whites":[2000,9000]},
        {"id":"light.h61c3","name":"H61C3","names":["gv2mqtt-1f80c5323236724e"],"online":true,"on":true,"brightness":69,"color":"#FF8000","kelvin":null,"dims":true,"colors":true,"whites":[2000,9000]},
        {"id":"light.hall","name":"Hall","names":[],"online":true,"on":false,"brightness":null,"color":null,"kelvin":null,"dims":false,"colors":false,"whites":null}]}""")
    private fun lit(status: Status = Status.Online) = paired(status).also {
        it.seen = Seen(status, JsonObject(state.jsonObject + ("lighting" to JsonObject(state["lighting"]!!.jsonObject + ("lights" to Json.parseToJsonElement("[$shelf,$ceiling,$keys]"))))))
        it.lights.effects = listOf(Triple("html:a", "Aurora", true), Triple("html:b", "Deep sea", false), Triple("breathe", "Breathe", false), Triple("candle", "Candle", false))
        it.lights.take(hass)
    }
    @Test fun lights() {
        picture("lights") { LightsScreen(lit()) }
        rule.onNodeWithText("H61C3").assertDoesNotExist(); rule.onNodeWithText("Hall").assertExists()
        rule.onNodeWithText("Left to SignalRGB").assertExists(); rule.onNodeWithText("Good night").assertExists()
        rule.onNodeWithText("Deckenlicht").performClick(); rule.mainClock.advanceTimeBy(500); snap("lights-effects")
        rule.onNodeWithText("White").performClick(); rule.mainClock.advanceTimeBy(500); snap("lights-white")
    }
    @Test fun lightsAdjust() {
        val hub = lit()
        fun show(text: String) { hub.lights.effect = effect("2A:11:C5:32:32:36:72:4F", Json.parseToJsonElement(text)) }
        show("""{"effect":"html:a","name":"Aurora","own":false,"error":"","missing":[],"settings":[
            {"key":"speed","label":"Speed","type":"number","min":1,"max":20,"values":[],"value":8},{"key":"glow","label":"Glow","type":"number","min":0,"max":1,"values":[],"value":0.4},
            {"key":"tint","label":"Color","type":"color","min":0,"max":100,"values":[],"value":"#25B7EF"},{"key":"mode","label":"Direction","type":"combobox","min":0,"max":100,"values":["Left","Right","Both"],"value":"Right"},
            {"key":"wrap","label":"Mirror","type":"boolean","min":0,"max":100,"values":[],"value":true}]}""")
        picture("lights-adjust") { LightsScreen(hub) }
        rule.onNodeWithText("Deckenlicht").performClick(); rule.mainClock.advanceTimeBy(500)
        rule.onNodeWithText("Adjust").performClick(); rule.mainClock.advanceTimeBy(500); snap("lights-adjust")
        rule.onNodeWithText("Use the shared settings again").assertDoesNotExist()
        rule.onNodeWithText("Left").performClick(); rule.mainClock.advanceTimeBy(100)
        assertEquals("Left", hub.lights.effect!!.settings.first { it.key == "mode" }.value.text)
        assertEquals("a change makes them this lamp's own", true, hub.lights.effect!!.own)
    }
    @Test fun stepsOfASetting() {
        fun of(min: Double, max: Double) = Setting("a", "A", "number", min, max, emptyList(), null)
        assertEquals("10", of(1.0, 20.0).at(.49f).toString()); assertEquals("0.5", of(0.0, 1.0).at(.51f).toString()); assertEquals("20", of(1.0, 20.0).at(1f).toString())
    }
    @Test fun lightsWithoutThePc() {
        picture("lights-away") { LightsScreen(lit(Status.Offline)) }
        rule.onNodeWithText("H61C3").assertExists(); rule.onNodeWithText("Effects").assertDoesNotExist(); rule.onNodeWithText("Movie night").assertDoesNotExist()
    }
    private val plays = Json.parseToJsonElement("""{"here":false,"effects":[{"id":"wave","name":"Wave","favorite":false},{"id":"html:b","name":"Deep sea","favorite":true}],"lamps":[
        {"id":"1F:80:C5:32:32:36:72:4E","name":"Schranklampe","effect":"html:b","effect_name":"Deep sea","brightness":40,"playing":true},{"id":"2A:11:C5:32:32:36:72:4F","name":"Deckenlicht","effect":"wave","effect_name":"Wave","brightness":55,"playing":false}]}""")
    @Test fun lightsOfTheServer() {
        picture("lights-server") { LightsScreen(lit(Status.Offline).also { it.lights.take(hass, plays) }) }
        rule.onNodeWithText("H61C3").assertDoesNotExist()
        rule.onNodeWithText("Schranklampe").performClick(); rule.mainClock.advanceTimeBy(500)
        rule.onNodeWithText("Adjust").assertExists(); rule.onNodeWithText("DreamView").assertDoesNotExist(); snap("lights-server")
    }
    @Test fun wayWithoutThePc() {
        val all = lamps(null, hass["lights"].items, away = plays["lamps"].items); val shelf = all.first { it.name == "Schranklampe" }; val ceiling = all.first { it.name == "Deckenlicht" }
        assertEquals(3, all.size); assertEquals("html:b", shelf.look.effect); assertEquals(40, shelf.look.brightness)
        assertEquals("one that is over does not show", false, ceiling.look.moving)
        assertEquals("the server makes effects", Way.Server, way(ceiling, Look(effect = "wave"))); assertNull("but has no screen", way(ceiling, Look(effect = SCREEN)))
        assertEquals("anything plain ends them there", Way.Home, way(shelf, Look(color = "#FF0000"))); assertNull(way(all.first { it.name == "Hall" }, Look(effect = "wave")))
        val alone = lamps(null, emptyList(), away = plays["lamps"].items)
        assertEquals("also without Home Assistant", listOf(Way.Server, Way.Server), alone.map { way(it, Look(effect = "wave")) }); assertNull(way(alone[0], Look(on = false)))
        assertEquals("the PC goes first", listOf(null), lamps(Json.parseToJsonElement("[${this.shelf}]").items, emptyList(), away = plays["lamps"].items).map { it.server })
    }
    @Test @Config(qualifiers = "w712dp-h1138dp-port-360dpi") fun lightsUpright() = picture("lights-upright") { LightsScreen(lit()) }
    @Test fun wayToALamp() {
        fun of(text: String) = Json.parseToJsonElement("[$text]").items
        val home = hass["lights"].items
        val (one, two) = lamps(of("$shelf,$ceiling"), home)
        assertEquals("a plain lamp goes through Home Assistant", Way.Home, way(one, Look(color = "#FF0000")))
        assertEquals("an effect is made by the PC", Way.Pc, way(one, Look(effect = "html:a")))
        assertEquals("and ended by it", Way.Pc, way(two, Look(color = "#FF0000")))
        assertEquals("without Home Assistant the PC does it", Way.Pc, way(lamps(of(shelf), emptyList())[0], Look(on = false)))
        val away = lamps(null, home)
        assertEquals("under the PC's name", "Deckenlicht", lamps(null, home, mapOf("2A:11:C5:32:32:36:72:4F" to "Deckenlicht"))[0].name)
        assertEquals(3, away.size); assertEquals(Way.Home, way(away[0], Look(on = false))); assertNull(way(away[0], Look(effect = "html:a")))
        assertEquals("a keyboard is only the PC's", null, lamps(of(keys), home)[0].home)
    }
    @Test fun changesInARow() {
        assertEquals(Look(brightness = 40, color = "#FF0000"), Lights.merge(Look(color = "#FF0000"), Look(brightness = 40)).copy(on = null))
        assertEquals(Look(on = false), Lights.merge(Look(color = "#FF0000"), Look(on = false)))
        assertEquals("a white ends a colour", Look(kelvin = 2700), Lights.merge(Look(color = "#FF0000"), Look(kelvin = 2700)).copy(on = null))
        assertEquals("a colour ends an effect", false, Look(on = true, effect = "html:a").then(Look(color = "#00FF00")).moving)
        assertEquals("a brightness does not", true, Look(on = true, effect = "html:a").then(Look(brightness = 5)).moving)
    }
    @Test fun activityHistory() = picture("activity-history") { ActivityScreen(paired(), history, 3) }
    @Test fun deck() = picture("deck") { Everything(paired(), Tab.Deck, Quiet.No) {} }
    @Test fun deckEdit() {
        picture("deck") { Everything(paired(), Tab.Deck, Quiet.No) {} }
        rule.onNodeWithText("Edit").performClick(); rule.mainClock.advanceTimeBy(500); snap("deck-edit")
        rule.onNodeWithText("Movie night").performClick(); rule.mainClock.advanceTimeBy(500); snap("deck-key")
    }
    @Test fun buttonsShowWhatThePcSays() {
        picture("deck") { Everything(paired(), Tab.Deck, Quiet.No) {} }
        rule.onNodeWithText("Desk Gaming").assertIsSelected().assertIsEnabled()
        rule.onNodeWithText("TV Gaming").assertIsNotSelected().assertIsEnabled()
    }
    @Test fun gamesList() = picture("games") { Everything(paired(), Tab.Games, Quiet.No) {} }
    @Test fun activityNow() = picture("activity-now") { ActivityScreen(paired(), report, 0) }
    @Test fun activityApps() = picture("activity-apps") { ActivityScreen(paired(), report, 1) }
    @Test fun activityGames() = picture("activity-games") { ActivityScreen(paired(), report, 2) }
    @Test fun settings() = picture("settings") { Everything(paired(), Tab.Settings, Quiet.No) {} }
    @Test fun pairing() = picture("pairing") { Everything(hub.also { it.forget() }, Tab.Home, Quiet.No) {} }
    @Test fun rest() = picture("rest") { Everything(paired(), Tab.Home, Quiet.Rest) {} }
    @Test fun showcase() = picture("showcase") { Everything(paired(), Tab.Home, Quiet.Show) {} }
    /** A landscape as wide as Steam's pictures, because nothing is loaded in tests. */
    private fun landscape() = Bitmap.createBitmap(3840, 1240, Bitmap.Config.ARGB_8888).also { b ->
        val canvas = android.graphics.Canvas(b); val p = android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG)
        p.shader = android.graphics.LinearGradient(0f, 0f, 0f, 900f, intArrayOf(0xFF1B2A49.toInt(), 0xFF7A4E7E.toInt(), 0xFFF2A65A.toInt()), null, android.graphics.Shader.TileMode.CLAMP)
        canvas.drawPaint(p); p.shader = null
        p.color = 0xFFFFE3B0.toInt(); canvas.drawCircle(2100f, 620f, 120f, p)
        for ((i, color) in listOf(0xFF6B4A78, 0xFF45375F, 0xFF2A2744, 0xFF14162B).withIndex()) {
            p.color = color.toInt()
            canvas.drawPath(android.graphics.Path().apply {
                moveTo(0f, 1240f)
                for (x in 0..3840 step 8) lineTo(x.toFloat(), (620 + i * 130 + 110 * kotlin.math.sin(x / (260.0 - i * 30) + i * 2) + 45 * kotlin.math.sin(x / 71.0 + i) + 14 * kotlin.math.sin(x / 19.0)).toFloat())
                lineTo(3840f, 1240f); close()
            }, p)
        }
    }
    private fun wallpaper(name: String, hub: Hub, minute: Long, ready: () -> Boolean) {
        rule.setContent { WithIcons { CompositionLocalProvider(LocalNow provides { now }) { Box(Modifier.background(Ground)) { Showcase(hub, minute) } } } }
        rule.waitUntil(8000) { ready() }
        rule.waitForIdle(); snap(name)
    }
    @Test fun showcaseWithArt() {
        File(ApplicationProvider.getApplicationContext<Application>().cacheDir, "covers").run { mkdirs(); File(this, "0-wide2.jpg").outputStream().use { landscape().compress(Bitmap.CompressFormat.JPEG, 90, it) } }
        val hub = paired().also { it.save(Options(covers = true)) }
        wallpaper("wallpaper-game", hub, now / 60_000 + 6) { hub.covers.ready("steam-0 wide") != null }
    }
    private fun jpeg() = java.io.ByteArrayOutputStream().also { landscape().compress(Bitmap.CompressFormat.JPEG, 90, it) }.toByteArray()
    private fun keptDesktop(hub: Hub) = hub.also { kotlinx.coroutines.runBlocking { it.desktop.keep("a", jpeg()) } }
    @Test fun showcaseOfTheDesktop() {
        val hub = keptDesktop(paired())
        hub.seen = Seen(Status.Online, JsonObject((state as JsonObject) + mapOf("game" to JsonNull, "play" to JsonNull)))
        wallpaper("wallpaper-desktop", hub, now / 60_000 + 6) { hub.desktop.picture != null }
        rule.onNodeWithText("34%").assertExists(); rule.onNodeWithText("Firefox", substring = true, ignoreCase = true).assertDoesNotExist()
    }
    @Test fun showcaseWhileThePcIsOff() {
        val hub = keptDesktop(paired(Status.Offline))
        wallpaper("wallpaper-off", hub, now / 60_000) { hub.desktop.picture != null }
        rule.onNodeWithText("34%").assertDoesNotExist(); rule.onNodeWithText("Sample game").assertDoesNotExist()
        val later = Desktop(ApplicationProvider.getApplicationContext(), hub.store)
        kotlinx.coroutines.runBlocking { later.open() }
        assertEquals("kept for the next start", 3840, later.picture?.width)
        later.drop(); assertNull(hub.store.desktop)
    }
    @Test fun assistant() {
        val hub = paired()
        var next by mutableStateOf(hub)
        picture("ai-not-allowed") { Everything(next, Tab.Ai, Quiet.No) {} }
        rule.onNodeWithText("Ask the PC").assertExists()
        hub.store.pairing = hub.pairing!!.copy(scopes = scopes + "assistant")
        val own = Hub(ApplicationProvider.getApplicationContext(), hub.store).also { it.seen = hub.seen }
        fun shown(name: String) { rule.waitForIdle(); rule.mainClock.advanceTimeBy(500); snap(name) }
        own.assistant.ready = Json.parseToJsonElement("""{"installed":false,"downloading":true,"size":7490975914,"have":2200000000}"""); next = own; shown("ai-download")
        own.assistant.ready = Json.parseToJsonElement("""{"installed":true,"downloading":false,"game":null}"""); shown("ai-start"); rule.onNodeWithText("Which programs use the most memory").assertExists()
        own.assistant.text = "delete the screenshots on my desktop"
        own.assistant.take(Json.parseToJsonElement("""{"valid":true,"safe":false,"undo":true,"unsure":[],"note":"Deletes all screenshots on the desktop.","command":"Get-ChildItem -Path 'C:\\Users\\You\\Desktop' -File -Filter '*screenshot*' | Remove-Item"}"""))
        shown("ai-review"); rule.onNodeWithText("Recycle Bin", substring = true).assertExists(); rule.onNodeWithText("Run").assertIsEnabled()
        own.assistant.take(Json.parseToJsonElement("""{"valid":true,"safe":false,"undo":false,"unsure":["Stop-Process"],"note":"Ends Notepad.","command":"Stop-Process -Name notepad"}"""))
        shown("ai-warning"); rule.onNodeWithText("Luma cannot undo this: Stop-Process").assertExists()
        own.assistant.take(Json.parseToJsonElement("""{"valid":true,"opens":"www.google.com","safe":false,"undo":true,"unsure":[],"note":"Opens a search for cat GIFs.","command":"Start-Process 'https://www.google.com/search?q=cat+gifs&udm=2'"}"""))
        shown("ai-web"); rule.onNodeWithText("Opens www.google.com in the PC's browser. Your words go there.").assertExists()
        own.assistant.take(Json.parseToJsonElement("""{"valid":true,"safe":true,"undo":true,"unsure":[],"note":"Finds large PDF files from last month.","command":"Get-ChildItem -Path 'C:\\Users\\You' -Recurse -File -Filter *.pdf -ErrorAction SilentlyContinue | Where-Object { ${'$'}_.Length -gt 10MB }"}"""))
        assertEquals(Assistant.Stage.Running, own.assistant.stage)
        own.assistant.show(Json.parseToJsonElement("""{"files":[{"name":"invoice 2026.pdf","path":"C:\\Users\\You\\Downloads\\invoice 2026.pdf","size":12582912,"at":"2026-12-28 18:20"},{"name":"Plans","path":"C:\\Users\\You\\Documents\\Plans","size":-1,"at":"2026-12-02 09:11"}],"count":2,"text":"","errors":[],"deleted":0,"kept":0}"""))
        shown("ai-files"); rule.onNodeWithText("2 results.").assertExists(); rule.onNodeWithText("invoice 2026.pdf").assertExists()
        assertEquals("Done. 3 in the Recycle Bin.", outcome(Json.parseToJsonElement("""{"deleted":3}"""), false))
        own.assistant.take(Json.parseToJsonElement("""{"command":"","note":"Cannot book a flight."}""")); shown("ai-no"); rule.onNodeWithText("No command fits", substring = true).assertExists()
    }
    @Test fun sleepAsksFirst() {
        val hub = paired()
        picture("home") { Everything(hub, Tab.Home, Quiet.No) {} }
        rule.onNodeWithContentDescription("Sleep PC").performClick(); rule.mainClock.advanceTimeBy(500)
        assertTrue(hub.sleepy); snap("sleep")
        rule.onNodeWithText("Cancel").performClick(); assertFalse(hub.sleepy)
    }
    @Test fun idle() {
        val min = 60_000L
        assertEquals(listOf(Quiet.No, Quiet.Show, Quiet.Show, Quiet.Rest), listOf(4, 5, 59, 60).map { quiet(it * min, 5 * min, true, true, false) })
        assertEquals("a game keeps its picture", Quiet.Show, quiet(300 * min, 5 * min, true, true, true))
        assertEquals("nothing to show", Quiet.Rest, quiet(5 * min, 5 * min, true, false, false))
        assertEquals(listOf(Quiet.Dim, Quiet.Rest), listOf(5, 10).map { quiet(it * min, 5 * min, false, true, true) })
        assertEquals("never", Quiet.No, quiet(900 * min, 0, true, true, true))
    }
    @Test fun subjects() {
        fun of(text: String) = subject(Json.parseToJsonElement(text), games)
        assertEquals(Subject("Sample game", "steam-0"), of("""{"game":"x.exe","play":{"name":"Sample Game!"}}""")!!.copy(title = "Sample game"))
        assertEquals(Subject("Right", "steam-9"), of("""{"game":"x","playing":{"title":"Right","id":"steam-9"},"play":{"name":"Wrong"}}"""))
        assertNull(of("""{"game":null,"foreground":"steam","front":{"app":"steam","title":"Steam"}}"""))
    }
    @Test @Config(qualifiers = "w712dp-h1138dp-port-360dpi") fun upright() = picture("home-upright") { Everything(paired(), Tab.Home, Quiet.No) {} }
}
