package luma.tablet

import kotlinx.serialization.json.*
import luma.link.*

/** One button: what it says, and the command Core runs. "wake" is the only one the tablet does itself. */
data class Key(val label: String, val icon: String, val op: String, val id: String? = null, val value: Int? = null) {
    val command get() = Command(op, id, value)
}

data class Page(val name: String, val keys: List<Key?>)

/** Pages of [columns] by [rows] places. A place can be empty. */
data class Deck(val columns: Int, val rows: Int, val pages: List<Page>) {
    val size get() = columns * rows

    fun at(page: Int, place: Int) = pages.getOrNull(page)?.keys?.getOrNull(place)

    fun put(page: Int, place: Int, key: Key?) = edit(page) { keys ->
        List(maxOf(size, keys.size)) { if (it == place) key else keys.getOrNull(it) }
    }

    /** Dropping a button on another one swaps them. */
    fun move(page: Int, from: Int, to: Int): Deck {
        val a = at(page, from); val b = at(page, to)
        return put(page, from, b).put(page, to, a)
    }

    fun addPage() = copy(pages = pages + Page("Page ${pages.size + 1}", emptyList()))
    fun removePage(page: Int) = if (pages.size < 2) this else copy(pages = pages.filterIndexed { i, _ -> i != page })
    fun rename(page: Int, name: String) = copy(pages = pages.mapIndexed { i, p -> if (i == page) p.copy(name = name) else p })

    /** Buttons that no longer fit move to the empty places, and what is left over to new pages. None is lost. */
    fun resize(columns: Int, rows: Int): Deck {
        val room = columns * rows
        val next = pages.flatMap { page ->
            if (page.keys.drop(room).all { it == null }) listOf(page.copy(keys = page.keys.take(room)))
            else page.keys.filterNotNull().chunked(room).mapIndexed { i, keys -> Page(if (i == 0) page.name else "${page.name} ${i + 1}", keys) }
        }
        return Deck(columns, rows, next)
    }

    private fun edit(page: Int, change: (List<Key?>) -> List<Key?>) =
        copy(pages = pages.mapIndexed { i, p -> if (i == page) p.copy(keys = change(p.keys)) else p })

    fun write() = buildJsonObject {
        put("columns", columns); put("rows", rows)
        putJsonArray("pages") {
            for (p in pages) addJsonObject {
                put("name", p.name)
                putJsonArray("keys") {
                    for (k in p.keys) if (k == null) add(JsonNull) else addJsonObject {
                        put("label", k.label); put("icon", k.icon); put("op", k.op)
                        k.id?.let { put("id", it) }; k.value?.let { put("value", it) }
                    }
                }
            }
        }
    }.toString()

    companion object {
        fun read(text: String): Deck {
            val d = Json.parseToJsonElement(text)
            return Deck(d["columns"].long!!.toInt().coerceIn(2, 8), d["rows"].long!!.toInt().coerceIn(1, 6), d["pages"].items.map { p ->
                Page(p["name"].text ?: "", (p["keys"] as? JsonArray).orEmpty().map { k ->
                    k["op"].text?.let { Key(k["label"].text ?: "", k["icon"].text ?: "bolt", it, k["id"].text, k["value"].long?.toInt()) }
                })
            }.ifEmpty { listOf(Page("Main", emptyList())) })
        }

        /** Something to start with, from what this PC has. */
        fun first(state: JsonElement?, scopes: Set<String>): Deck {
            val fixed = listOf(
                Key("Previous", "player-skip-back", "media.previous"), Key("Play", "player-play", "media.toggle"), Key("Next", "player-skip-forward", "media.next"),
                Key("Quieter", "volume-2", "volume.down"), Key("Louder", "volume", "volume.up"),
            )
            val own = (profiles(state).take(4) + scenes(state).take(5) + Key("Mute", "volume-3", "volume.mute")).filter { allowed(it, scopes) }
            return Deck(5, 3, listOf(Page("Main", (fixed.map { it.takeIf { allowed(it, scopes) } } + own).take(15))))
        }
    }
}

// What can become a button.
fun profiles(state: JsonElement?) = state["display"]["profiles"].items.mapNotNull { it["name"].text }.map {
    Key(it, if (it.contains("tv", true)) "device-tv" else "device-desktop", "display.apply", it)
}
fun scenes(state: JsonElement?) = state["lighting"]["scenes"].items.mapNotNull { s -> s["id"].text?.let { Key(s["name"].text ?: it, "bulb", "lighting.apply", it) } }
fun outputs(state: JsonElement?) = state["audio"]["devices"].items.filter { it["available"].flag }.mapNotNull { d ->
    val o = d["output"] ?: d
    o["id"].text?.let { Key(o["name"].text ?: it, "headphones", "audio.select", it) }
}
fun programs(state: JsonElement?) = state["allowed"].items.mapNotNull { it.text }.map { Key(it.replace('_', ' ').replaceFirstChar(Char::uppercase), "rocket", "app.launch", it) }
fun hotkeys(state: JsonElement?) = state["hotkeys"].items.mapNotNull { h -> h["id"].text?.let { Key(h["name"].text ?: it, "keyboard", "hotkey.press", it) } }

val simple = listOf(
    Key("Play", "player-play", "media.toggle"), Key("Next", "player-skip-forward", "media.next"), Key("Previous", "player-skip-back", "media.previous"),
    Key("Mute", "volume-3", "volume.mute"), Key("Louder", "volume", "volume.up"), Key("Quieter", "volume-2", "volume.down"),
    Key("Light settings", "settings", "lighting.settings"), Key("Monitors off", "device-desktop", "display.sleep"),
    Key("Wake PC", "power", "wake"), Key("Sleep PC", "moon", "system.sleep"),
)

private val scopeOf = mapOf("display" to "display", "audio" to "audio", "volume" to "audio", "app" to "apps", "game" to "apps", "hotkey" to "apps",
    "lighting" to "lighting", "media" to "media", "script" to "scripts", "system" to "sleep")

fun allowed(key: Key, scopes: Set<String>) = key.op == "wake" || scopeOf[key.op.substringBefore('.')] in scopes

/** The part of Core that has to be there for a button to work. */
private fun module(key: Key) = when (key.op.substringBefore('.')) {
    "display" -> if (key.op == "display.sleep") "agent" else null // Core answers with the reason itself.
    "audio", "volume" -> null
    "app", "lighting", "media", "system", "hotkey" -> "agent"
    else -> null
}

fun works(key: Key, seen: Seen, scopes: Set<String>): Boolean = when {
    key.op == "wake" -> seen.status != Status.Online
    seen.status != Status.Online || !allowed(key, scopes) -> false
    else -> module(key)?.let { seen.state["modules"][it].text == "ready" } ?: true
}

/** Whether what the button does is what the PC reports right now. Never what was only asked for. */
fun active(key: Key, state: JsonElement?): Boolean = when (key.op) {
    "display.apply" -> state["display"]["active"].text == key.id
    "lighting.apply" -> state["lighting"]["scene"].text == key.id && !state["lighting"]["dirty"].flag
    "audio.select" -> state["audio"]["defaults"]["multimedia"].text == key.id
    "volume.mute" -> state["volume"]["muted"].flag
    "media.toggle" -> state["media"]["playing"].flag
    else -> false
}

/** Core's reasons in words. */
fun words(error: String) = when (error) {
    "unreachable" -> "The PC did not answer. Nobody knows whether it still ran."
    "outcome_unknown" -> "The PC took too long. It may still happen."
    "busy", "outputs_busy" -> "The PC is still busy with the last one."
    "agent_unreachable" -> "Luma's helper on the PC is not running."
    "not_installed" -> "Luma AI is not set up on the PC yet."
    "game_running" -> "Off while a game runs, so that it takes no graphics memory from it."
    "no_working_command" -> "The model found no command that works. Try other words."
    "model_failed" -> "The model on the PC could not be started or did not answer."
    "ai_unreachable" -> "The connection to the PC was lost. Nothing was changed."
    "took_too_long" -> "Stopped after a minute. Try naming a folder."
    "stopped_halfway" -> "Stopped after ten minutes. Part of it may be done."
    "not_offered" -> "That command is not the latest one. Ask again."
    "powershell_failed" -> "That did not work. Part of it may be done."
    "missing_scope" -> "This tablet was paired without that right."
    "unknown_game" -> "This game is not installed any more."
    "steam_missing", "steam_failed" -> "Steam did not start."
    "not_approved" -> "This program is not on the PC's list any more."
    "already_running" -> "It is already running."
    "unknown_hotkey" -> "This hotkey is not on the PC's list any more."
    "front_is_administrator" -> "The program in front runs as administrator. Windows lets Luma press no keys there."
    "input_blocked" -> "Windows did not take the keys. Is the PC locked?"
    "unknown_command" -> "Luma on the PC is too old for this."
    "output_command_failed" -> "The PC could not switch. It kept what it had."
    "switch_unfinished" -> "The PC could not switch, and could not go back either. Try once more."
    "screen_missing" -> "The screen of this profile is not connected to the PC, or it is off."
    "monarch_stuck" -> "Monarch on the PC is stuck. Close it there, then Luma switches by itself."
    "monarch_failed" -> "Monarch runs on the PC and could not switch. Close it, then Luma does it."
    "recovery_pending" -> "The PC is still undoing the last switch."
    "no_audio_output" -> "The PC has no sound output right now."
    "unknown_light_or_effect" -> "The PC does not know this lamp or effect any more."
    "the_pc_drives_them" -> "The PC is awake and drives the lamps itself."
    "invalid_change" -> "Luma Server does not take this value."
    "home_assistant_away" -> "Home Assistant does not answer."
    "home_assistant_refused_the_token" -> "Home Assistant does not accept the token that Luma Server has."
    "home_assistant_file" -> "Luma Server cannot read its file homeassistant.txt."
    "home_assistant_failed" -> "Home Assistant could not do that."
    "server_unreachable" -> "Luma Server does not answer."
    "no_server" -> "This PC has no Luma Server."
    "server_too_old" -> "Luma Server needs an update for this."
    "wrong_code" -> "The server could not pair. Is Android's page with the code still open?"
    "not_paired" -> "This tablet does not know the server yet."
    "another_tablet" -> "The server knows another tablet under this name. Stop managing it on the PC first."
    "tablet_unreachable" -> "The server does not reach this tablet. Are both in the same network?"
    "no_door" -> "Wireless debugging is off, or Android's page with the code was closed."
    "no_network" -> "The tablet is not connected to your network."
    "no_address" -> "The PC has not told its network address yet. Connect once while it is on."
    "another_certificate" -> "Something else answers at the PC's address."
    "declined" -> "The PC said no."
    "request_expired" -> "Nobody answered on the PC."
    "ask_later" -> "The PC does not take a question right now. Try again in a moment."
    "wrong_or_expired_code" -> "That code is wrong or no longer valid. Make a new one on the PC."
    "not_core" -> "That was not Luma. Check the address."
    "bad_address" -> "That is not an address."
    else -> "That did not work ($error)."
}
