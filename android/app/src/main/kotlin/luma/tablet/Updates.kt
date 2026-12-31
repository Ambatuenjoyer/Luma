package luma.tablet

import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import kotlinx.serialization.json.Json
import luma.link.*

private const val RELEASE = "https://github.com/Ambatuenjoyer/Luma/releases/download/nightly"
const val NEWEST = "$RELEASE/Luma-Tablet.apk"

/** The number of the newest build if it is newer than this app. Null also when nobody can tell, such as for a build made at home. */
suspend fun newerBuild(own: Int = BuildConfig.VERSION_CODE, at: String = "$RELEASE/version.json"): Int? = withContext(Dispatchers.IO) {
    if (own <= 1) return@withContext null
    runCatching {
        val reply = okhttp3.OkHttpClient().newCall(okhttp3.Request.Builder().url(at).build()).execute().use { if (it.isSuccessful) it.body!!.string() else return@withContext null }
        newest(reply)?.takeIf { it > own }
    }.getOrNull()
}

/** Windows writes the file, with a mark at its start. */
internal fun newest(text: String): Int? = runCatching { Json.parseToJsonElement(text.removePrefix("\uFEFF"))["build"].long?.toInt() }.getOrNull()

/** Where the tablet stands with Luma Server, for Settings and for the pages that need it. */
fun serverWords(hub: Hub): String {
    val trouble = hub.serverTrouble
    return when {
        trouble == "nothing_yet" -> "Luma Server has nothing from this PC yet. It comes while the PC is on."
        trouble == "server_too_old" -> words(trouble)
        hub.hasServer && trouble != null -> words(trouble) + " The tablet keeps trying."
        hub.hasServer -> "Luma Server is connected: it shows this PC's activity while the PC is away" + if (hub.past?.canWake == true) ", and wakes it." else "."
        trouble != null -> "No access to Luma Server yet: " + words(trouble)
        else -> "No access to Luma Server. The tablet gets it by itself while the PC is on, if the PC is connected to one."
    }
}
