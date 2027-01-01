package luma.tablet

import androidx.compose.runtime.*
import kotlinx.coroutines.*
import kotlinx.serialization.json.*
import luma.link.*

/** What a lamp shows, or a change of it, where null stays as it is. A [kelvin] of 0 is a colour. [effect] is "" for none, and [SCREEN] for DreamView. */
data class Look(val on: Boolean? = null, val brightness: Int? = null, val color: String? = null, val kelvin: Int? = null, val effect: String? = null) {
    /** This one with [next] on top of it. A lamp shows one thing, so a colour ends an effect, and any choice switches it on. */
    fun then(next: Look): Look {
        val shows = next.color != null || next.kelvin != null || next.effect != null
        return Look(next.on ?: if (shows || next.brightness != null) true else on, next.brightness ?: brightness,
            if (shows) next.color else color, if (shows) next.kelvin else kelvin, if (shows) next.effect else effect)
    }
    val moving get() = !effect.isNullOrEmpty()
}

const val SCREEN = "screen"

/**
 * One lamp, as Luma on the PC knows it ([pc]), as Home Assistant does ([home], its name there), and as Luma Server does ([server]),
 * which plays effects while the PC is off. One of them is always there, and [pc] and [server] never both.
 */
data class Lamp(val pc: String?, val home: String?, val name: String, val look: Look, val effectName: String? = null, val there: Boolean = true,
    val homeThere: Boolean = false, val usb: Boolean = false, val own: Boolean = true, val busy: String? = null,
    val dims: Boolean = true, val colors: Boolean = true, val whites: ClosedFloatingPointRange<Float>? = 2000f..9000f, val server: String? = null) {
    val id get() = pc ?: home ?: server!!
    /** Luma's own name for it, under which its effect is found. */
    val made get() = pc ?: server
}

/** One thing that can be set about an effect. [type] is number, hue, boolean, color, combobox, palette, or a text that is only shown. */
data class Setting(val key: String, val label: String, val type: String, val min: Double, val max: Double, val values: List<String>, val value: JsonElement?) {
    /** An effect names no step: short ranges get tenths, as on the PC. */
    val whole get() = max - min >= 5
    fun at(part: Float) = (min + (max - min) * part).let { if (whole) JsonPrimitive(Math.round(it)) else JsonPrimitive(Math.round(it * 10) / 10.0) }
}

/** The effect that [lamp] shows, with its settings for this lamp. They are not [own] while it has those that all lamps share. */
data class Effect(val lamp: String, val id: String, val own: Boolean, val trouble: String?, val settings: List<Setting>)

fun effect(lamp: String, answer: JsonElement?) = Effect(lamp, answer["effect"].text.orEmpty(), answer["own"].flag,
    answer["error"].text?.ifEmpty { null }?.let { "This effect reported an error: $it" } ?: answer["missing"].items.mapNotNull { it.text }.ifEmpty { null }?.let { "Asks for things Luma does not have: ${it.joinToString()}" },
    answer["settings"].items.mapNotNull { s -> Setting(s["key"].text ?: return@mapNotNull null, s["label"].text ?: s["key"].text!!, s["type"].text.orEmpty(), s["min"].number ?: 0.0, s["max"].number ?: 100.0, s["values"].items.mapNotNull { it.text }, s["value"]) })

enum class Way { Pc, Home, Server }

/**
 * Plain light goes through Home Assistant, so that automations and Alexa know at once. What moves is made by the PC, and only
 * the PC can end it: a lamp in the middle of an effect would paint over what somebody else tells it. While the PC is off Luma Server
 * makes effects, and ends its own before it passes something plain on to Home Assistant.
 */
fun way(lamp: Lamp, change: Look): Way? = when {
    change.moving -> if (lamp.pc != null) Way.Pc else if (lamp.server != null && change.effect != SCREEN) Way.Server else null
    lamp.home != null && lamp.homeThere && !(lamp.pc != null && lamp.look.moving) -> Way.Home
    lamp.pc != null -> Way.Pc
    lamp.server != null && change.on != false && change.color == null && change.kelvin == null && (change.brightness != null || change.effect != null) -> Way.Server
    else -> null
}

private fun plain(id: String) = id.lowercase().filter { it.isLetterOrDigit() }

private fun same(id: String, home: JsonElement) = plain(id).length >= 12 && home["names"].items.any { plain(id) in plain(it.text.orEmpty()) }

/** The lamps of both. [called] has the PC's names for its lamps. [pc] is null while the PC is away: then those of Home Assistant can be reached, and [away], for which Luma Server plays effects. */
fun lamps(pc: List<JsonElement>?, home: List<JsonElement>, called: Map<String, String> = emptyMap(), away: List<JsonElement> = emptyList()): List<Lamp> {
    val left = home.toMutableList(); val alone = (if (pc == null) away else emptyList()).filter { it["id"].text != null }.toMutableList()
    fun shown(a: JsonElement) = a["effect"].text.orEmpty().takeIf { a["playing"].flag }.orEmpty()
    val own = pc.orEmpty().mapNotNull { l ->
        val id = l["id"].text ?: return@mapNotNull null
        val same = left.firstOrNull { h -> !l["usb"].flag && same(id, h) }?.also(left::remove)
        val effect = if (l["ambient"].flag) SCREEN else l["effect"].text.orEmpty()
        Lamp(id, same["id"].text, l["name"].text ?: id, Look(l["on"].flag, l["brightness"].long?.toInt(), l["color"].text, l["kelvin"].long?.toInt() ?: 0, effect), l["effect_name"].text?.ifEmpty { null },
            l["online"].flag || same["online"].flag, same["online"].flag, l["usb"].flag, l["own"].flag || !l["usb"].flag, l["busy"].text?.ifEmpty { null })
    }
    return own + left.mapNotNull { h ->
        val id = h["id"].text ?: return@mapNotNull null
        val mine = alone.firstOrNull { same(it["id"].text!!, h) }?.also(alone::remove)
        val plays = mine?.let(::shown).orEmpty()
        val whites = h["whites"].items.mapNotNull { it.number?.toFloat() }
        Lamp(null, id, mine["name"].text ?: called.entries.find { same(it.key, h) }?.value ?: h["name"].text ?: id, Look(h["on"].flag || plays != "", (if (plays != "") mine["brightness"].long else null)?.toInt() ?: h["brightness"].long?.toInt(), h["color"].text, h["kelvin"].long?.toInt() ?: 0, plays), mine["effect_name"].text?.takeIf { plays != "" }, h["online"].flag, h["online"].flag,
            dims = h["dims"].flag, colors = h["colors"].flag, whites = if (whites.size == 2 && whites[0] < whites[1]) whites[0]..whites[1] else null, server = mine["id"].text)
    } + alone.map { a ->
        val plays = shown(a)
        Lamp(null, null, a["name"].text ?: a["id"].text!!, Look(plays != "", a["brightness"].long?.toInt(), effect = plays), a["effect_name"].text?.takeIf { plays != "" }, dims = plays != "", colors = false, whites = null, server = a["id"].text)
    }
}

/** What the page about lamps shows and does. Runs on the main thread. */
class Lights(private val hub: Hub, private val scope: CoroutineScope) {
    private var home by mutableStateOf<JsonElement?>(null)
    /** What Luma Server can play on the lamps, while it may: not as long as the PC is awake. */
    private var away by mutableStateOf<JsonElement?>(null)
    /** Why Home Assistant is not there, although Luma Server knows of it. */
    var trouble by mutableStateOf<String?>(null); private set
    var effects by mutableStateOf<List<Triple<String, String, Boolean>>>(emptyList()); internal set

    /** The settings of the effect that was looked at last. */
    var effect by mutableStateOf<Effect?>(null); internal set
    /** Why there are none. */
    var silent by mutableStateOf<String?>(null); private set
    private val turned = mutableMapOf<String, Map<String, JsonElement>>()
    private var turning: Job? = null
    private var touched = 0L

    private class Wish(val look: Look, val until: Long)
    // What was sent and not reported back yet. A slider would jump back and forth without it.
    private val wishes = mutableStateMapOf<String, Wish>()
    private val waiting = mutableMapOf<String, Look>()
    private val sending = mutableMapOf<String, Job>()

    private val online get() = hub.seen.status == Status.Online
    /** False with a Core from before this page. */
    val known get() = !online || hub.seen.state["lighting"]["lights"] != null
    private val found get() = lamps(if (online) hub.seen.state["lighting"]["lights"].items else null, home["lights"].items, called, away["lamps"].items)
    private var called by mutableStateOf(hub.store.lamps)
    val all: List<Lamp> get() = found.map { l ->
        val wish = wishes[l.id]?.look ?: return@map l
        l.copy(look = l.look.then(wish), effectName = if (wish.effect != null) choices(l).find { it.first == wish.effect }?.second else l.effectName)
    }
    /** What [lamp] can show apart from a colour. Only the PC has a screen to follow, and some effects run only there. */
    fun choices(lamp: Lamp): List<Triple<String, String, Boolean>> = if (lamp.pc != null) listOf(Triple(SCREEN, "DreamView", false)) + effects else if (lamp.server != null) listed(away["effects"]) else emptyList()
    private fun listed(answer: JsonElement?) = answer.items.mapNotNull { e -> e["id"].text?.let { Triple(it, e["name"].text ?: it, e["favorite"].flag) } }.sortedBy { !it.third }
    /** Luma's own scenes need the PC, those of Home Assistant do not. */
    val scenes: List<Key> get() = (if (online) scenes(hub.seen.state) else emptyList()) + home["scenes"].items.mapNotNull { s -> s["id"].text?.let { Key(s["name"].text ?: it, "bulb", HOME, it) } }

    internal fun take(answer: JsonElement?, plays: JsonElement? = null) { home = answer; away = plays?.takeIf { !it["here"].flag } }
    internal fun clear() { home = null; away = null; trouble = null; effects = emptyList(); wishes.clear(); effect = null; silent = null; turned.clear() }

    suspend fun look() {
        val now = System.currentTimeMillis()
        wishes.entries.filter { it.value.until < now }.forEach { wishes.remove(it.key) }
        if (online) hub.seen.state["lighting"]["lights"].items.filter { !it["usb"].flag }.mapNotNull { l -> l["name"].text?.let { (l["id"].text ?: return@mapNotNull null) to it } }.toMap()
            .let { if (it.isNotEmpty() && it != called) { called = it; hub.store.lamps = it } }
        val on = hub.server ?: return
        // A server from before this has no such page. Without an answer the lamps stay as they were.
        if (online) away = null else try { on.effects().let { away = it.takeIf { !it["here"].flag } } } catch (e: LinkError) { if (e.code != "unreachable") away = null }
        try { home = on.lights(); trouble = null } catch (e: LinkError) {
            // 404 is a server without Home Assistant, or one from before this page.
            if (e.status == 404) clearHome() else { home = null; trouble = if (e.code == "unreachable") "server_unreachable" else e.code }
        }
    }
    private fun clearHome() { home = null; trouble = null }

    suspend fun load() {
        effects = try {
            listed(hub.core?.get("lights/effects"))
        } catch (e: LinkError) { return }
    }

    /** Only the newest value counts while a finger moves. */
    fun set(lamp: Lamp, change: Look) {
        if (way(lamp, change) == null) return
        val id = lamp.id
        waiting[id] = waiting[id]?.let { merge(it, change) } ?: change
        wishes[id] = Wish(wishes[id]?.let { merge(it.look, change) } ?: change, System.currentTimeMillis() + 8_000)
        if (sending[id]?.isActive == true) return
        sending[id] = scope.launch {
            while (true) {
                val next = waiting.remove(id) ?: break
                try { send(found.find { it.id == id } ?: lamp, next) }
                catch (e: LinkError) {
                    waiting.remove(id); wishes.remove(id)
                    hub.note = Note("${lamp.name}: ${words(e.code)}", false)
                    break
                }
                delay(80)
            }
        }
    }

    /** Asks the PC, or the server in its place, what can be set about the effect on [lamp]. Not while a finger is at it, or a slider would jump back. */
    suspend fun inspect(lamp: Lamp) {
        val id = lamp.made ?: return
        if (turning?.isActive == true || System.currentTimeMillis() - touched < 1_500) return
        val asked = touched
        try {
            val answer = effect(id, if (lamp.pc != null) (hub.core ?: return).get("lights/$id/effect") else (hub.server ?: return).effect(id))
            if (touched == asked) { effect = answer; silent = null }
        } catch (e: LinkError) { silent = if (e.status == 404 && e.code != "unknown_light_or_effect") "Luma on the PC has to be updated for this." else words(e.code) }
    }

    /** Changes the effect for [lamp] alone. */
    fun turn(lamp: Lamp, key: String, value: JsonElement) {
        val now = effect?.takeIf { it.lamp == lamp.made } ?: return
        effect = now.copy(own = true, settings = now.settings.map { if (it.key == key) it.copy(value = value) else it })
        touched = System.currentTimeMillis()
        turned[now.lamp] = turned[now.lamp].orEmpty() + (key to value)
        if (turning?.isActive == true) return
        turning = scope.launch {
            while (true) {
                val (id, values) = turned.entries.firstOrNull()?.toPair() ?: break
                turned.remove(id)
                if (!tell(lamp.name, id, buildJsonObject { put("settings", JsonObject(values)) })) break
                delay(80)
            }
        }
    }

    /** Back to the settings that all lamps share. */
    fun share(lamp: Lamp) {
        val id = lamp.made ?: return
        scope.launch { turned.remove(id); turning?.join(); if (tell(lamp.name, id, buildJsonObject { put("shared", JsonPrimitive(true)) })) { touched = 0; inspect(lamp) } }
    }

    private suspend fun tell(name: String, id: String, light: JsonObject): Boolean = try {
        if (online) (hub.core ?: throw LinkError("unreachable")).run(Command("lighting.set", id, light = light))
        else (hub.server ?: throw LinkError("no_server")).effect(id, light)
        true
    } catch (e: LinkError) { turned.clear(); touched = 0; hub.note = Note("$name: ${words(e.code)}", false); false }

    private suspend fun send(lamp: Lamp, change: Look) {
        val pc = lamp.pc
        if (way(lamp, change) == Way.Server) return (hub.server ?: throw LinkError("no_server")).effect(lamp.server!!, buildJsonObject {
            change.effect?.let { put("effect", JsonPrimitive(it)) }; change.brightness?.let { put("brightness", JsonPrimitive(it)) }
        })
        if (way(lamp, change) == Way.Home) {
            try { return hub.server!!.light(lamp.home!!, plainly(change)) }
            // Without it the PC does it itself. Setting the same twice does no harm.
            catch (e: LinkError) { if (pc == null || !online) throw e }
        }
        (hub.core ?: throw LinkError("unreachable")).run(Command("lighting.set", pc ?: throw LinkError("home_assistant_away"), light = fully(change)))
    }

    fun off() { for (l in all) if (l.look.on == true && l.there && l.own && l.busy == null) set(l, Look(on = false)) }

    fun scene(key: Key) {
        if (key.op != HOME) return hub.press(key)
        if (key in hub.busy) return
        hub.busy += key
        scope.launch {
            try {
                // An effect would go on over the scene.
                for (l in all) if (l.home != null && l.look.moving && l.pc != null) hub.core?.run(Command("lighting.set", l.pc, light = fully(Look(effect = ""))))
                for (l in all) if (l.server != null && l.look.moving) hub.server?.effect(l.server, buildJsonObject { put("effect", JsonPrimitive("")) })
                (hub.server ?: throw LinkError("no_server")).light(key.id!!, fully(Look(on = true)))
                hub.done += key; launch { delay(900); hub.done -= key }
                look()
            } catch (e: LinkError) { hub.note = Note("${key.label}: ${words(e.code)}", false) } finally { hub.busy -= key }
        }
    }

    companion object {
        const val HOME = "home.scene"
        /** Two changes as one that still says nothing about what neither of them did. */
        fun merge(a: Look, b: Look) = if (b.on == false) b else a.then(b).let { if (a.on == null && b.on == null) it.copy(on = null) else it }
    }
}

/** For Home Assistant, which knows nothing of Luma's effects. */
private fun plainly(l: Look) = buildJsonObject {
    if (l.on == false) { put("on", JsonPrimitive(false)); return@buildJsonObject }
    l.on?.let { put("on", JsonPrimitive(it)) }
    l.brightness?.let { put("brightness", JsonPrimitive(it)) }
    l.color?.let { put("color", JsonPrimitive(it)) }
    l.kelvin?.takeIf { it > 0 }?.let { put("kelvin", JsonPrimitive(it)) }
}

private fun fully(l: Look) = JsonObject(plainly(l) + buildMap {
    if (l.effect == SCREEN) put("ambient", JsonPrimitive(true)) else l.effect?.let { put("effect", JsonPrimitive(it)) }
})
