package luma.tablet

import kotlinx.serialization.json.Json
import luma.link.*
import org.junit.Assert.*
import org.junit.Test

class DeckTest {
    private fun key(name: String) = Key(name, "bolt", "media.next")
    private val deck = Deck(3, 2, listOf(Page("Main", listOf(key("a"), null, key("b")))))

    @Test fun `is the same after saving`() {
        val one = deck.put(0, 5, Key("Volume", "volume", "volume.set", value = 40)).addPage()
        assertEquals(one, Deck.read(one.write()))
    }
    @Test fun `dropping swaps`() {
        assertEquals(listOf("b", null, "a"), deck.move(0, 0, 2).pages[0].keys.take(3).map { it?.label })
        assertEquals(listOf(null, null, "b", null, "a", null), deck.move(0, 0, 4).pages[0].keys.map { it?.label })
    }
    @Test fun `a smaller grid loses no button`() {
        val full = Deck(3, 2, listOf(Page("Main", ('a'..'f').map { key("$it") })))
        val small = full.resize(2, 2)
        assertEquals(listOf("a", "b", "c", "d", "e", "f"), small.pages.flatMap { it.keys }.map { it?.label })
        assertEquals(listOf("Main", "Main 2"), small.pages.map { it.name })
    }
    @Test fun `lit only for what the PC confirms`() {
        val state = Json.parseToJsonElement("""{"display":{"active":"Desk","requested":"TV"},"lighting":{"scene":"s","dirty":true},"volume":{"muted":true},"modules":{"agent":"offline"}}""")
        fun k(op: String, id: String? = null) = Key("", "", op, id)
        assertTrue(active(k("display.apply", "Desk"), state)); assertFalse(active(k("display.apply", "TV"), state))
        assertFalse(active(k("lighting.apply", "s"), state)); assertTrue(active(k("volume.mute"), state))
        val seen = Seen(Status.Online, state)
        assertFalse(works(k("lighting.apply", "s"), seen, setOf("lighting"))) // The part that does it is not there.
        assertFalse(works(k("display.apply", "Desk"), seen, setOf("read"))); assertTrue(works(k("display.apply", "Desk"), seen, setOf("display")))
        assertFalse(works(k("display.sleep"), seen, setOf("display"))) // So is the one that turns the monitors off.
        assertFalse(works(k("volume.mute"), seen.copy(status = Status.Offline), setOf("audio"))); assertTrue(works(k("wake"), seen.copy(status = Status.Offline), emptySet()))
    }
    @Test fun `hotkeys come from the list on the PC`() {
        val state = Json.parseToJsonElement("""{"hotkeys":[{"id":"Ctrl-Shift-M","name":"Mute Discord","keys":"Ctrl+Shift+M"}],"modules":{"agent":"ready"}}""")
        val key = hotkeys(state).single()
        assertEquals(Key("Mute Discord", "keyboard", "hotkey.press", "Ctrl-Shift-M"), key)
        assertTrue(works(key, Seen(Status.Online, state), setOf("apps"))); assertFalse(works(key, Seen(Status.Online, state), setOf("read")))
        assertTrue(hotkeys(Json.parseToJsonElement("{}")).isEmpty()) // Luma on the PC before it knew hotkeys.
    }
    @Test fun `scales are round`() = assertEquals(listOf(20, 60, 160, 800, 1200), listOf(0.0, 41.0, 131.0, 799.0, 900.0).map(::step))
    @Test fun `burn-in steps stay small and move`() {
        val steps = (0L until 14).map(::shift)
        assertEquals(14, steps.toSet().size); assertTrue(steps.all { (x, y) -> x in -4..4 && y in -4..4 })
    }
}
