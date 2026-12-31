package luma.link

import java.security.MessageDigest
import java.security.SecureRandom
import javax.crypto.Mac
import javax.crypto.spec.SecretKeySpec

/** A PC this device is paired with. The token is a secret, [pin] is the SHA-256 of the PC's certificate. */
data class Pairing(
    val address: String,
    val id: String,
    val token: String,
    val pin: String,
    val scopes: Set<String>,
    val name: String? = null,
    val mac: String? = null,
    val broadcast: String? = null,
) {
    // Never into a log by accident.
    override fun toString() = "Pairing($id at $address)"
}

internal fun ByteArray.hex() = joinToString("") { "%02x".format(it) }
internal fun sha256(data: ByteArray) = MessageDigest.getInstance("SHA-256").digest(data).hex()
internal fun nonce() = ByteArray(32).also { SecureRandom().nextBytes(it) }.hex()

/** The code as Core counts it: upper case, without hyphens, and without the letters it never uses. */
fun cleanCode(typed: String) = typed.uppercase().filter { it.isLetterOrDigit() }
    .replace('O', '0').replace('I', '1').replace('L', '1')

internal fun proof(code: String, vararg parts: String): String = Mac.getInstance("HmacSHA256").run {
    init(SecretKeySpec(code.toByteArray(), "HmacSHA256"))
    doFinal(parts.joinToString("\n").toByteArray()).hex()
}

/** The six digits both screens show, see docs/CORE.md. */
internal fun number(pin: String, name: String, own: String, theirs: String) =
    "%06d".format(java.util.Locale.ROOT, proof(own, "luma-pair-number-v1", pin, theirs, name).take(8).toLong(16) % 1_000_000)

internal fun same(a: String, b: String) = MessageDigest.isEqual(a.toByteArray(), b.toByteArray())
