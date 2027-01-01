package luma.tablet

import android.content.Context
import android.graphics.BitmapFactory
import android.util.LruCache
import androidx.compose.runtime.*
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.asImageBitmap
import kotlinx.coroutines.*
import kotlinx.coroutines.sync.Semaphore
import kotlinx.coroutines.sync.withPermit
import okhttp3.OkHttpClient
import okhttp3.Request
import java.io.File

/** Pictures of Steam games, from Steam or from the copies Steam has on the PC, and then kept on the tablet. */
class Covers(context: Context, private val pc: suspend (String) -> ByteArray?) {
    private val folder = File(context.cacheDir, "covers")
    private val http by lazy { OkHttpClient() }
    private val few = Semaphore(4)
    private val missing = java.util.Collections.synchronizedSet(HashSet<String>())
    private val near = object : LruCache<String, ImageBitmap>(64 * 1024) {
        override fun sizeOf(key: String, value: ImageBitmap) = value.width * value.height * 4 / 1024
    }

    fun ready(game: String): ImageBitmap? = near[game]

    /** Null when nobody has one. Without [web] Steam is not asked. */
    suspend fun get(game: String, web: Boolean): ImageBitmap? =
        (if (web) load(game, game, "", 2) { steam(it, "library_600x900.jpg") } else null) ?: load(game, game, "-pc", 2) { fromPc(game, "tall") }

    /** The wide one, for the idle screen. The largest first: only Steam itself has that. */
    suspend fun wide(game: String, web: Boolean): ImageBitmap? {
        val key = "$game wide"
        return (if (web) load(key, game, "-wide2", 1) { steam(it, "library_hero_2x.jpg") } else null)
            ?: load(key, game, "-wide-pc", 1) { fromPc(game, "wide") }
            ?: if (web) load(key, game, "-wide", 1) { steam(it, "library_hero.jpg") } else null
    }

    /** Null when it cannot be asked, empty when there is none. */
    private fun steam(number: Long, name: String): ByteArray? = runCatching {
        http.newCall(Request.Builder().url("https://cdn.cloudflare.steamstatic.com/steam/apps/$number/$name").build()).execute()
            .use { reply -> if (reply.isSuccessful) reply.body!!.bytes() else if (reply.code == 404) ByteArray(0) else null }
    }.getOrNull()

    // Steam on the PC may get the picture later, so that there is none is remembered only until the app starts again.
    private suspend fun fromPc(game: String, kind: String): ByteArray? {
        if ("$game $kind" in missing) return null
        val data = pc("art/$game/$kind")
        if (data?.size == 0) missing += "$game $kind"
        return data?.takeIf { it.isNotEmpty() }
    }

    private suspend fun load(key: String, game: String, end: String, less: Int, fetch: suspend (Long) -> ByteArray?): ImageBitmap? = near[key] ?: withContext(Dispatchers.IO) {
        val number = game.removePrefix("steam-").toLongOrNull() ?: return@withContext null
        val file = File(folder, "$number$end.jpg")
        if (!file.exists()) few.withPermit {
            val data = fetch(number) ?: return@withPermit
            runCatching {
                folder.mkdirs()
                val part = File(folder, "$number$end.part")
                part.writeBytes(data)
                part.renameTo(file)
            }
        }
        if (file.length() == 0L) return@withContext null
        BitmapFactory.decodeFile(file.path, BitmapFactory.Options().apply { inSampleSize = less })?.asImageBitmap()?.also { near.put(key, it) }
    }
}

/** The PC's desktop background. The copy stays on the tablet, so it is there while the PC is off as well. */
class Desktop(context: Context, private val store: Store) {
    private val file = File(context.filesDir, "desktop.jpg")
    var picture by mutableStateOf<ImageBitmap?>(null); private set

    suspend fun open() { if (picture == null && store.desktop != null) picture = read() }
    private suspend fun read() = withContext(Dispatchers.IO) { BitmapFactory.decodeFile(file.path)?.asImageBitmap() }

    suspend fun keep(id: String, data: ByteArray) {
        withContext(Dispatchers.IO) { val part = File(file.path + ".part"); part.writeBytes(data); part.renameTo(file) }
        picture = read()
        store.desktop = id.takeIf { picture != null }
    }
    fun drop() { store.desktop = null; picture = null; file.delete() }
}
