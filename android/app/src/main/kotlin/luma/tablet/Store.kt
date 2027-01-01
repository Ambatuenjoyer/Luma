package luma.tablet

import android.content.Context
import android.security.keystore.KeyGenParameterSpec
import android.security.keystore.KeyProperties
import android.util.Base64
import kotlinx.serialization.json.*
import luma.link.*
import java.security.KeyStore
import javax.crypto.Cipher
import javax.crypto.KeyGenerator
import javax.crypto.SecretKey
import javax.crypto.spec.GCMParameterSpec

/** Turns text into something that is only of use on this tablet. */
interface Vault {
    fun close(text: String): String
    fun open(text: String): String
}

/** The key is made in the tablet's secure hardware and cannot leave it. */
object KeystoreVault : Vault {
    private fun key(): SecretKey {
        val store = KeyStore.getInstance("AndroidKeyStore").apply { load(null) }
        (store.getKey("pairing", null) as? SecretKey)?.let { return it }
        return KeyGenerator.getInstance(KeyProperties.KEY_ALGORITHM_AES, "AndroidKeyStore").run {
            init(KeyGenParameterSpec.Builder("pairing", KeyProperties.PURPOSE_ENCRYPT or KeyProperties.PURPOSE_DECRYPT)
                .setBlockModes(KeyProperties.BLOCK_MODE_GCM).setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE).build())
            generateKey()
        }
    }
    private fun cipher() = Cipher.getInstance("AES/GCM/NoPadding")
    override fun close(text: String): String = cipher().run {
        init(Cipher.ENCRYPT_MODE, key())
        Base64.encodeToString(iv + doFinal(text.toByteArray()), Base64.NO_WRAP)
    }
    override fun open(text: String): String = cipher().run {
        val data = Base64.decode(text, Base64.NO_WRAP)
        init(Cipher.DECRYPT_MODE, key(), GCMParameterSpec(128, data, 0, 12))
        String(doFinal(data, 12, data.size - 12))
    }
}

data class Options(
    /** Minutes without a touch until the screen dims. 0 is never. */
    val dim: Int = 5,
    /** Keep the screen on while the tablet charges. */
    val awake: Boolean = true,
    /** Fetch pictures of Steam games from Steam. */
    val covers: Boolean = true,
    /** Show what runs on the PC when nobody touches the tablet. */
    val picture: Boolean = true,
    /** Say so when something on the PC is unusual. */
    val alerts: Boolean = true,
)

class Store(context: Context, private val vault: Vault = KeystoreVault) {
    private val file = context.getSharedPreferences("luma", Context.MODE_PRIVATE)

    var pairing: Pairing?
        get() = runCatching {
            val p = Json.parseToJsonElement(vault.open(file.getString("pairing", null) ?: return null))
            Pairing(p["address"].text!!, p["id"].text!!, p["token"].text!!, p["pin"].text!!,
                p["scopes"].items.mapNotNull { it.text }.toSet(), p["name"].text, p["mac"].text, p["broadcast"].text)
        }.getOrNull()
        set(p) = file.edit().apply {
            if (p == null) remove("pairing") else putString("pairing", vault.close(buildJsonObject {
                put("address", p.address); put("id", p.id); put("token", p.token); put("pin", p.pin)
                putJsonArray("scopes") { p.scopes.forEach { add(it) } }
                put("name", p.name); put("mac", p.mac); put("broadcast", p.broadcast)
            }.toString()))
        }.apply()

    /** Access to Luma Server, if the PC has one. */
    var pass: Pass?
        get() = runCatching {
            val p = Json.parseToJsonElement(vault.open(file.getString("pass", null) ?: return null))
            Pass(p["address"].text!!, p["pin"].text!!, p["token"].text!!)
        }.getOrNull()
        set(p) = file.edit().apply {
            if (p == null) remove("pass") else putString("pass", vault.close(buildJsonObject { put("address", p.address); put("pin", p.pin); put("token", p.token) }.toString()))
        }.apply()

    /** Null until the first deck was made. An emptied deck stays empty. */
    var deck: Deck?
        get() = file.getString("deck", null)?.let { runCatching { Deck.read(it) }.getOrNull() }
        set(d) = file.edit().putString("deck", d?.write()).apply()

    /** The newest of the PC's alerts that somebody has put away here. Core counts them upwards. */
    var heard: Long
        get() = file.getLong("heard", 0)
        set(id) = file.edit().putLong("heard", id).apply()

    /** Which of the PC's desktop pictures the kept copy is. */
    var desktop: String?
        get() = file.getString("desktop", null)
        set(id) = file.edit().putString("desktop", id).apply()

    /** Whether somebody here wants Luma Server to manage this tablet. */
    var managed: Boolean
        get() = file.getBoolean("managed", false)
        set(on) = file.edit().putBoolean("managed", on).apply()

    /** What the PC calls its lamps, for the time in which only Home Assistant is there to ask. */
    var lamps: Map<String, String>
        get() = runCatching { Json.parseToJsonElement(file.getString("lamps", null)!!).jsonObject.mapNotNull { (k, v) -> v.text?.let { k to it } }.toMap() }.getOrDefault(emptyMap())
        set(all) = file.edit().putString("lamps", buildJsonObject { for ((k, v) in all) put(k, v) }.toString()).apply()

    var options: Options
        get() = Options(file.getInt("dim", 5), file.getBoolean("awake", true), file.getBoolean("covers", true), file.getBoolean("picture", true), file.getBoolean("alerts", true))
        set(o) = file.edit().putInt("dim", o.dim).putBoolean("awake", o.awake).putBoolean("covers", o.covers).putBoolean("picture", o.picture).putBoolean("alerts", o.alerts).apply()
}
