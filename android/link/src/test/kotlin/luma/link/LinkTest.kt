package luma.link

import kotlinx.coroutines.*
import kotlinx.coroutines.flow.first
import kotlinx.serialization.json.*
import org.junit.Assert.*
import org.junit.Assume.assumeTrue
import org.junit.Test

class LinkTest {
    @Test fun `the proof is the one in CORE md`() =
        assertEquals("5912fc7c981e714f5ab870570feff60781737d53fe3b963d8e65d218e3b599db", proof("0123456789AB", "luma-pair-device-v1", "aa", "bb", "Tablet"))

    @Test fun `a code can be typed carelessly`() = assertEquals("7K3MQ2ZD81VX", cleanCode(" 7k3m-q2zd 8lvx"))

    @Test fun `magic packet`() {
        val packet = magicPacket("01:23:45:67:89:ab")
        assertEquals(102, packet.size)
        assertEquals("ffffffffffff0123456789ab", packet.copyOf(12).hex())
        assertEquals("0123456789ab", packet.copyOfRange(96, 102).hex())
        assertArrayEquals(packet, magicPacket("0123456789ab"))
    }

    @Test fun `pauses grow and stay bounded`() = assertEquals(listOf(1000L, 1000L, 2000L, 30000L, 30000L), listOf(0, 1, 2, 6, 900).map(Link::pause))

    @Test fun `null and missing are the same`() {
        val state = Json.parseToJsonElement("""{"a":null,"b":{"c":4.5,"d":"x"}}""")
        assertNull(state["a"]); assertNull(state["a"]["z"]); assertEquals(4.5, state["b"]["c"].number); assertNull(state["b"]["d"].number)
    }
}

/** Against a real Core: LUMA_HOST=address LUMA_CODE=code, the code given with every scope. */
class RealCoreTest {
    @Test fun `pairs, follows and commands`() = runBlocking {
        val host = System.getenv("LUMA_HOST").orEmpty()
        assumeTrue(host.isNotEmpty())
        val wrong = runCatching { pair(host, "000000000000", "Guess") }.exceptionOrNull() as LinkError
        assertEquals("wrong_or_expired_code", wrong.code)
        val mine = pair(host, System.getenv("LUMA_CODE"), "Kotlin test")
        assertTrue("read" in mine.scopes)
        val bad = runCatching { Core(mine.copy(pin = "ab".repeat(32))).get("state") }.exceptionOrNull() as LinkError
        assertEquals("another_certificate", bad.code)
        var saved = mine
        // Start at an address where nothing is, as after the router has handed out a new one.
        val link = Link(mine.copy(address = near(host).first { it != host })) { saved = it }
        val job = launch(Dispatchers.Default) { link.run() }
        val seen = withTimeout(60_000) { link.seen.first { it.status == Status.Online && it.state["hardware"] != null } }
        assertEquals(host, saved.address)
        assertNotNull(saved.mac)
        println("PC ${saved.name}, wake ${saved.mac} ${saved.broadcast}, memory ${seen.state["hardware"]["memory"]}")
        val unknown = runCatching { link.core.run(Command("game.launch", "steam-1")) }.exceptionOrNull() as LinkError
        assertEquals("unknown_game", unknown.code)
        val report = link.core.get("activity/report?days=7")
        assertEquals(7, report["daily"].items.size)
        job.cancelAndJoin()
    }
}
