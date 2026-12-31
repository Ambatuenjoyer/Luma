package luma.tablet

import android.content.Context
import android.graphics.BitmapFactory
import android.util.LruCache
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.asImageBitmap
import kotlinx.coroutines.*
import kotlinx.coroutines.sync.Semaphore
import kotlinx.coroutines.sync.withPermit
import okhttp3.OkHttpClient
import okhttp3.Request
import java.io.File

/** Pictures of Steam games, straight from Steam and then kept on the tablet. */
class Covers(context: Context) {
    private val folder = File(context.cacheDir, "covers")
    private val http by lazy { OkHttpClient() }
    private val few = Semaphore(4)
    private val near = object : LruCache<String, ImageBitmap>(64 * 1024) {
        override fun sizeOf(key: String, value: ImageBitmap) = value.width * value.height * 4 / 1024
    }

    fun ready(game: String): ImageBitmap? = near[game]

    /** Null when Steam has none, which is so for some newer games, or cannot be reached. */
    suspend fun get(game: String): ImageBitmap? = load(game, game, "library_600x900.jpg", "", 2)

    /** The wide one, for the idle screen. */
    suspend fun wide(game: String): ImageBitmap? = 
        load("$game wide", game, "library_hero_2x.jpg", "-wide2", 1) ?: load("$game wide", game, "library_hero.jpg", "-wide", 1)

    private suspend fun load(key: String, game: String, name: String, end: String, less: Int): ImageBitmap? = near[key] ?: withContext(Dispatchers.IO) {
        val number = game.removePrefix("steam-").toLongOrNull() ?: return@withContext null
        val file = File(folder, "$number$end.jpg")
        if (!file.exists()) few.withPermit {
            runCatching {
                val request = Request.Builder().url("https://cdn.cloudflare.steamstatic.com/steam/apps/$number/$name").build()
                http.newCall(request).execute().use { reply ->
                    // An empty file remembers that there is none.
                    val data = if (reply.isSuccessful) reply.body!!.bytes() else if (reply.code == 404) ByteArray(0) else return@use
                    folder.mkdirs()
                    val part = File(folder, "$number$end.part")
                    part.writeBytes(data)
                    part.renameTo(file)
                }
            }
        }
        if (file.length() == 0L) return@withContext null
        BitmapFactory.decodeFile(file.path, BitmapFactory.Options().apply { inSampleSize = less })?.asImageBitmap()?.also { near.put(key, it) }
    }
}
