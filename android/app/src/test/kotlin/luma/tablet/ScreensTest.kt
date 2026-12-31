package luma.tablet

import android.app.Application
import android.graphics.Bitmap
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.runtime.*
import androidx.compose.ui.Modifier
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
        "host":{"name":"Sample PC"},"uptime":15000,"game":"sample.exe","outputs_at":1,
        "modules":{"agent":"ready","frames":"ready"},
        "hardware":{"at":$now,"cpu":{"percent":34.2,"temperature":null},"memory":{"used":15400000000,"total":34000000000},
          "gpu":{"percent":91,"temperature":68,"memory_used":7900000000,"memory_total":12800000000}},
        "volume":{"level":66,"muted":false},
        "media":{"title":"Sample song","artist":"Sample artist","album":"Sample album","playing":true,"position_ms":61000,"duration_ms":215000,"position_at":${now - 20000},"can_next":true,"can_previous":true},
        "display":{"active":"Desk Gaming","profiles":[{"name":"Desk Gaming"},{"name":"TV Gaming"}]},
        "audio":{"defaults":{"multimedia":"a"},"devices":[{"available":true,"output":{"id":"a","name":"Headphones"}}]},
        "lighting":{"scene":"s1","dirty":false,"scenes":[{"id":"s1","name":"Movie night"},{"id":"s2","name":"Focus"}]},"allowed":["editor"],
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
    private val games = listOf("Sample game", "Second game", "A game with a rather long name in the list", "Another", "One more").mapIndexed { i, n -> Key(n, "device-gamepad-2", "game.launch", "steam-$i") }
    private val scopes = setOf("read", "apps", "media", "lighting", "display", "audio")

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
    @Test fun homeAsleep() { picture("home-asleep") { Everything(paired(Status.Offline), Tab.Home, Quiet.No) {} }; rule.onNodeWithText("Wake PC").assertIsEnabled(); rule.onNodeWithText("34%").assertDoesNotExist() }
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
    @Test @Config(qualifiers = "w712dp-h1138dp-port-360dpi") fun upright() = picture("home-upright") { Everything(paired(), Tab.Home, Quiet.No) {} }
}
