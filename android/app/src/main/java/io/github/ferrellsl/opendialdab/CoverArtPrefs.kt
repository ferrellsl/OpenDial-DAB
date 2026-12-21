package io.github.ferrellsl.opendialdab

import android.content.Context
import java.io.File
import java.security.MessageDigest

/** The cover-art settings (⚙ → Cover art), in their own preferences file. Off by default. */
object CoverArtPrefs {
    private const val PREFS = "cover_art"
    private const val KEY_ONLINE = "online"
    private const val KEY_MB = "cache_mb"
    private const val KEY_DAYS = "max_days"
    val SIZES_MB = intArrayOf(20, 50, 100, 250, 500)
    val DAYS = intArrayOf(7, 30, 90, 365)

    private fun p(c: Context) = c.applicationContext.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
    fun online(c: Context) = p(c).getBoolean(KEY_ONLINE, false)
    fun cacheMb(c: Context): Long = p(c).getInt(KEY_MB, 50).toLong()
    fun maxDays(c: Context): Long = p(c).getInt(KEY_DAYS, 30).toLong()
    fun setOnline(c: Context, on: Boolean) = p(c).edit().putBoolean(KEY_ONLINE, on).apply()
    fun setCacheMb(c: Context, mb: Int) = p(c).edit().putInt(KEY_MB, mb).apply()
    fun setMaxDays(c: Context, d: Int) = p(c).edit().putInt(KEY_DAYS, d).apply()
}

/**
 * Pictures the listener blocked (a wrong cover, an ad slide), by content (SHA-1), kept in a file.
 * The desktop apps do the same (engine/cover/dabsong.cpp, BlockList).
 */
class BlockList(private val file: File) {
    private val hashes = LinkedHashSet<String>()

    init {
        runCatching { file.readLines().map { it.trim() }.filter { it.length == 40 }.forEach { hashes.add(it) } }
    }

    val count get() = synchronized(hashes) { hashes.size }
    fun isBlocked(data: ByteArray?) = data != null && data.isNotEmpty() && synchronized(hashes) { hash(data) in hashes }
    fun block(data: ByteArray) = synchronized(hashes) {
        if (hashes.add(hash(data))) {
            while (hashes.size > 500) hashes.remove(hashes.first())
            save()
        }
    }
    fun clear() = synchronized(hashes) { hashes.clear(); save() }

    private fun save() { runCatching { file.writeText(hashes.joinToString("\n", postfix = "\n")) } }
    private fun hash(b: ByteArray) = MessageDigest.getInstance("SHA-1").digest(b).joinToString("") { "%02x".format(it) }
}
