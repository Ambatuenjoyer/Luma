package luma.link

import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.runInterruptible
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
class LinkError(val code: String, val status: Int = 0) : IOException(code)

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
    if (status !in 200..299) throw LinkError(body["error"].text ?: "http_$status", status)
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

    internal fun events(listener: WebSocketListener): WebSocket =
        http.newWebSocket(request("events").build(), listener)

    fun close() {
        http.dispatcher.cancelAll()
        http.connectionPool.evictAll()
        http.dispatcher.executorService.shutdown()
    }
}

data class Command(val op: String, val id: String? = null, val value: Int? = null) {
    val slow get() = op == "script.run"
    fun json() = buildJsonObject {
        put("op", op)
        id?.let { put("id", it) }
        value?.let { put("value", it) }
    }
}
