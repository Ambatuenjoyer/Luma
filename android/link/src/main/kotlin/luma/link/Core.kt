package luma.link

import kotlinx.coroutines.*
import kotlinx.serialization.json.*
import okhttp3.*
import okhttp3.MediaType.Companion.toMediaType
import okhttp3.RequestBody.Companion.toRequestBody
import java.io.IOException
import java.security.SecureRandom
import java.security.cert.CertificateException
import java.security.cert.X509Certificate
import java.util.concurrent.TimeUnit
import javax.net.ssl.SSLContext
import javax.net.ssl.X509TrustManager

const val PORT = 17644

/** Why something did not work. [code] is Core's own word for it, or one of ours. */
class LinkError(val code: String, val status: Int = 0, val retry: Long? = null) : IOException(code)

/**
 * Accepts exactly one certificate. Without a pin, which only happens while pairing,
 * it accepts any and remembers which: the pairing proofs then show whether it was the right one.
 */
private class Pin(val expected: String?) : X509TrustManager {
    @Volatile var seen: String? = null
    override fun getAcceptedIssuers() = emptyArray<X509Certificate>()
    override fun checkClientTrusted(chain: Array<X509Certificate>, type: String) = throw CertificateException("not a server")
    override fun checkServerTrusted(chain: Array<X509Certificate>, type: String) {
        val found = sha256(chain[0].encoded)
        if (expected != null && !same(expected, found)) throw CertificateException(OTHER)
        seen = found
    }
}

private const val OTHER = "another_certificate"

private fun client(pin: Pin): OkHttpClient {
    val tls = SSLContext.getInstance("TLS").apply { init(null, arrayOf(pin), SecureRandom()) }
    return OkHttpClient.Builder()
        .sslSocketFactory(tls.socketFactory, pin)
        .hostnameVerifier { _, _ -> true } // The certificate is pinned. The PC's address may change.
        .protocols(listOf(Protocol.HTTP_1_1))
        .followRedirects(false)
        .proxy(java.net.Proxy.NO_PROXY)
        .retryOnConnectionFailure(false) // A command must never be sent twice.
        .connectTimeout(4, TimeUnit.SECONDS)
        .pingInterval(10, TimeUnit.SECONDS)
        .build()
}

private fun url(address: String, path: String): HttpUrl {
    val host = address.trim()
    return HttpUrl.Builder().scheme("https").host(host.substringBefore(':'))
        .port(host.substringAfter(':', "$PORT").toInt()).build().resolve("/v1/$path")!!
}

private fun OkHttpClient.ask(request: Request, seconds: Long): JsonElement {
    val call = newBuilder().readTimeout(seconds, TimeUnit.SECONDS).build().newCall(request)
    val (status, text) = try {
        call.execute().use { it.code to it.body!!.string() }
    } catch (e: IOException) {
        throw LinkError(if (generateSequence<Throwable>(e) { it.cause }.any { it.message == OTHER }) OTHER else "unreachable")
    }
    val body = runCatching { Json.parseToJsonElement(text) }.getOrNull()
    if (status !in 200..299) throw LinkError(body["error"].text ?: "http_$status", status, body["retry_in"].long)
    return body ?: JsonNull
}

private fun body(value: JsonObject) = value.toString().toRequestBody("application/json".toMediaType())

/** Pairs with the PC at [address]. Returns only once the PC has proved that it knows the code as well. */
suspend fun pair(address: String, code: String, name: String): Pairing = runInterruptible(Dispatchers.IO) {
    val pin = Pin(null)
    val http = client(pin)
    val key = cleanCode(code)
    val nonce = nonce()
    try {
        // The proof covers the certificate, so there has to be a connection before the request can be written.
        // Core answers this one with 401. That is expected.
        runCatching { http.ask(Request.Builder().url(url(address, "state")).build(), 10) }
            .exceptionOrNull()?.let { if (it !is LinkError || it.status == 0) throw it }
        val seen = pin.seen ?: throw LinkError("unreachable")
        val strict = client(Pin(seen))
        val reply = try {
            strict.ask(Request.Builder().url(url(address, "pair")).post(body(buildJsonObject {
                put("name", name); put("nonce", nonce); put("proof", proof(key, "luma-pair-device-v1", seen, nonce, name))
            })).build(), 15)
        } finally { strict.connectionPool.evictAll() }
        val token = reply["token"].text ?: throw LinkError("not_core")
        if (!same(reply["proof"].text ?: "", proof(key, "luma-pair-core-v1", seen, nonce, token))) throw LinkError("not_core")
        Pairing(address.trim(), reply["id"].text ?: "", token, seen, reply["scopes"].items.mapNotNull { it.text }.toSet())
    } catch (e: IllegalArgumentException) {
        throw LinkError("bad_address")
    } finally { http.connectionPool.evictAll() }
}

/** What the PC and this device both show while the owner decides. */
class Asked internal constructor(val number: String, val seconds: Long, internal val request: String, internal val http: OkHttpClient, internal val pin: String)

/**
 * Asks the PC at [address] to let this device in, without a code. [show] gets the six digits that both screens have to show:
 * they are made from the certificate, so equal digits mean that nobody sits in between. Returns once the owner pressed Allow.
 */
suspend fun ask(address: String, name: String, show: (Asked) -> Unit): Pairing {
    val nonce = nonce()
    val asked = runInterruptible(Dispatchers.IO) {
        val first = Pin(null)
        val open = client(first)
        val opened = try {
            open.ask(post(address, "pair/request") { put("name", name); put("commitment", sha256(nonce.toByteArray())) }, 10)
        } catch (e: IllegalArgumentException) {
            throw LinkError("bad_address")
        } finally { open.connectionPool.evictAll() }
        val seen = first.seen ?: throw LinkError("unreachable")
        val request = opened["request"].text ?: throw LinkError("not_core")
        val theirs = opened["nonce"].text ?: throw LinkError("not_core")
        val http = client(Pin(seen))
        val time = http.ask(post(address, "pair/confirm") { put("request", request); put("nonce", nonce) }, 10)["expires_in"].long ?: 90
        Asked(number(seen, name, nonce, theirs), time, request, http, seen)
    }
    fun step(path: String) = post(address, path) { put("request", asked.request) }
    var open = true
    try {
        show(asked)
        val end = System.nanoTime() + (asked.seconds + 5) * 1_000_000_000
        while (System.nanoTime() < end) {
            delay(1000)
            val reply = try { runInterruptible(Dispatchers.IO) { asked.http.ask(step("pair/result"), 10) } } catch (e: LinkError) {
                if (e.code == "unreachable") continue // The question stays open for a while.
                open = false
                throw e
            }
            if (reply["status"].text != "ok") continue
            open = false
            return Pairing(address.trim(), reply["id"].text ?: "", reply["token"].text ?: throw LinkError("not_core"), asked.pin, reply["scopes"].items.mapNotNull { it.text }.toSet())
        }
        throw LinkError("request_expired")
    } finally {
        // Whoever leaves takes the question off the PC's screen.
        // Closing writes to the network as well, which Android does not allow on the main thread.
        withContext(NonCancellable + Dispatchers.IO) {
            if (open) runCatching { asked.http.ask(step("pair/cancel"), 5) }
            asked.http.connectionPool.evictAll()
        }
    }
}

private fun post(address: String, path: String, build: JsonObjectBuilder.() -> Unit) =
    Request.Builder().url(url(address, path)).post(body(buildJsonObject(build))).build()

/** Requests to a paired PC. */
class Core(pairing: Pairing) {
    /** What the PC tells about itself is added while connected. Address, token and pin stay. */
    @Volatile var pairing = pairing; internal set
    private val http = client(Pin(pairing.pin))

    private fun request(path: String) = Request.Builder().url(url(pairing.address, path)).header("Authorization", "Bearer ${pairing.token}")

    suspend fun get(path: String): JsonElement = runInterruptible(Dispatchers.IO) { http.ask(request(path).build(), 15) }

    /**
     * Runs a command and returns what Core confirmed. Everything else is a [LinkError], including
     * a lost connection: then nobody knows whether it ran, and it is not tried again.
     */
    suspend fun run(command: Command): JsonElement? = runInterruptible(Dispatchers.IO) {
        val reply = http.ask(request("commands").post(body(command.json())).build(), if (command.slow) 660 else 110)
        if (reply["status"].text != "ok") throw LinkError(reply["error"].text ?: "failed")
        reply["result"]
    }

    /** For everything that is no command, such as a question to Luma AI. Sent once, like a command. */
    suspend fun post(path: String, value: JsonObject, seconds: Long): JsonElement = runInterruptible(Dispatchers.IO) { http.ask(request(path).post(body(value)).build(), seconds) }

    /** Tells the PC that this device is not paired any more. */
    suspend fun leave() { runInterruptible(Dispatchers.IO) { http.ask(request("self").delete().build(), 5) } }

    /**
     * Access to Luma Server, which keeps what this PC measured and is there while the PC sleeps.
     * The PC vouches for this device, so there is nothing to type. Every call ends the access from before.
     */
    suspend fun pass(): Pass = runInterruptible(Dispatchers.IO) {
        val reply = http.ask(request("pass").post(body(JsonObject(emptyMap()))).build(), 15)
        Pass(reply["address"].text ?: throw LinkError("not_core"), reply["pin"].text ?: throw LinkError("not_core"), reply["token"].text ?: throw LinkError("not_core"))
    }

    internal fun events(listener: WebSocketListener): WebSocket =
        http.newWebSocket(request("events").build(), listener)

    fun close() {
        http.dispatcher.cancelAll()
        // Closing writes to the network as well, which Android does not allow on the main thread.
        http.dispatcher.executorService.run { execute { http.connectionPool.evictAll() }; shutdown() }
    }
}

/** Access to a Luma Server. [address] is with its port. */
data class Pass(val address: String, val pin: String, val token: String) {
    override fun toString() = "Pass($address)"
}

/** Requests to Luma Server, all of them about the one PC that vouched for this device. */
class Server(val pass: Pass) {
    private val http = client(Pin(pass.pin))
    private fun request(path: String) = Request.Builder().url(url(pass.address, path)).header("Authorization", "Bearer ${pass.token}")

    /** The PC as it was when it last said something. */
    suspend fun last(): JsonElement = runInterruptible(Dispatchers.IO) { http.ask(request("last").build(), 10) }
    suspend fun history(days: Int, today: Long): JsonElement = runInterruptible(Dispatchers.IO) { http.ask(request("insights?days=$days&today=$today").build(), 15) }
    /** The stream decks that tablets of this PC have left there, the newest first. */
    suspend fun decks(): JsonElement = runInterruptible(Dispatchers.IO) { http.ask(request("decks").build(), 10) }
    suspend fun keep(deck: JsonObject) { runInterruptible(Dispatchers.IO) { http.ask(request("decks").put(body(deck)).build(), 10) } }
    /** Unraid and the services at home. */
    suspend fun house(): JsonElement = runInterruptible(Dispatchers.IO) { http.ask(request("house").build(), 15) }
    /** Lamps and scenes of Home Assistant. */
    suspend fun lights(): JsonElement = runInterruptible(Dispatchers.IO) { http.ask(request("lights").build(), 10) }
    suspend fun light(id: String, change: JsonObject) { runInterruptible(Dispatchers.IO) { http.ask(request("lights/$id").post(body(change)).build(), 10) } }
    /** Lamps and effects that the server can play while the PC is off. */
    suspend fun effects(): JsonElement = runInterruptible(Dispatchers.IO) { http.ask(request("effects").build(), 10) }
    suspend fun effect(lamp: String): JsonElement = runInterruptible(Dispatchers.IO) { http.ask(request("effects/$lamp").build(), 10) }
    suspend fun effect(lamp: String, change: JsonObject) { runInterruptible(Dispatchers.IO) { http.ask(request("effects/$lamp").post(body(change)).build(), 15) } }
    /** Sends the wake-up call from the server, which is wired as a rule. */
    suspend fun wake() { runInterruptible(Dispatchers.IO) { http.ask(request("wake").post(body(JsonObject(emptyMap()))).build(), 10) } }
    /** Whether the server manages this tablet, and has a connection to it. */
    suspend fun managed(): JsonElement = runInterruptible(Dispatchers.IO) { http.ask(request("tablet").build(), 25) }
    /** Lets the server manage this tablet through [port], or says where it is now. [pair] is the port and code Android shows the first time. */
    suspend fun manage(port: Int, pair: Pair<Int, String>?, names: Map<String, String>) {
        val about = buildJsonObject {
            put("port", port)
            if (pair != null) putJsonObject("pair") { put("port", pair.first); put("code", pair.second) }
            putJsonObject("names") { names.forEach { (id, name) -> put(id, name) } }
        }
        runInterruptible(Dispatchers.IO) { http.ask(request("tablet").post(body(about)).build(), 45) }
    }
    suspend fun unmanage() { runInterruptible(Dispatchers.IO) { http.ask(request("tablet").delete().build(), 10) } }
    suspend fun leave() { runInterruptible(Dispatchers.IO) { http.ask(request("self").delete().build(), 5) } }

    fun close() {
        http.dispatcher.cancelAll()
        http.dispatcher.executorService.run { execute { http.connectionPool.evictAll() }; shutdown() }
    }
}

data class Command(val op: String, val id: String? = null, val value: Int? = null, val light: JsonObject? = null) {
    val slow get() = op == "script.run"
    fun json() = buildJsonObject {
        put("op", op)
        if (op == "system.sleep") put("confirm", true) // The screens ask for a long press.
        id?.let { put("id", it) }
        value?.let { put("value", it) }
        light?.let { put("light", it) }
    }
}
