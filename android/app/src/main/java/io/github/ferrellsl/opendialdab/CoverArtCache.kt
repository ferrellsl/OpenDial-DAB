package io.github.ferrellsl.opendialdab

import java.io.File
import java.security.MessageDigest

/**
 * Cover art online, part 3: the pictures found, kept in a folder so a song heard again never
 * touches the network. Plain Kotlin + java.io, no Android (easy to copy to the other versions).
 *
 * One file per song, named by a hash of the song's key and the time it was found:
 *     3f2a...9c.1766212345.img      a picture (JPEG/PNG bytes as the catalog sent them)
 *     3f2a...9c.1766212345.miss     looked up, nothing found (empty; not asked again for a while)
 * The file's "last modified" time is the last time the picture was SHOWN, so trimming the
 * folder to its size limit drops the pictures shown least recently. The age limit counts from
 * the time a picture was found (in the name), so old pictures get looked up again in time.
 */
class CoverArtCache(private val dir: File) {

    /** One file of the folder, as [plan] sees it. */
    data class Entry(val name: String, val bytes: Long, val foundMs: Long, val shownMs: Long, val miss: Boolean)

    companion object {
        const val MB = 1024L * 1024L
        const val DAY_MS = 24L * 60 * 60 * 1000
        /** "Not found" is asked again after this long at most (catalogs add songs). */
        const val MISS_MAX_AGE_MS = 7 * DAY_MS

        fun hash(key: String): String =
            MessageDigest.getInstance("SHA-1").digest(key.toByteArray()).joinToString("") { "%02x".format(it) }

        /**
         * Which files to delete: everything older than [maxAgeMs] (misses: older than
         * [MISS_MAX_AGE_MS] too), then the pictures shown least recently until the rest fits in
         * [maxBytes]. Pure, so it can be tested without files.
         */
        fun plan(entries: List<Entry>, maxBytes: Long, maxAgeMs: Long, nowMs: Long): Set<String> {
            val drop = HashSet<String>()
            val keep = ArrayList<Entry>()
            for (e in entries) {
                val limit = if (e.miss) minOf(maxAgeMs, MISS_MAX_AGE_MS) else maxAgeMs
                if (nowMs - e.foundMs > limit) drop += e.name else keep += e
            }
            var total = keep.sumOf { it.bytes }
            if (total > maxBytes) {
                for (e in keep.sortedBy { it.shownMs }) {
                    if (total <= maxBytes) break
                    drop += e.name
                    total -= e.bytes
                }
            }
            return drop
        }

        /** "hash.found.img" -> its parts, or null for a file that isn't ours. */
        fun parse(name: String): Triple<String, Long, Boolean>? {
            val parts = name.split('.')
            if (parts.size != 3) return null
            val miss = when (parts[2]) { "img" -> false; "miss" -> true; else -> return null }
            val found = parts[1].toLongOrNull() ?: return null
            return Triple(parts[0], found * 1000, miss)
        }
    }

    /** What the cache knows about a song. */
    sealed class Hit {
        class Picture(val bytes: ByteArray) : Hit()
        object Miss : Hit()
    }

    private fun files(): Array<File> = dir.listFiles() ?: emptyArray()

    private fun fileFor(key: String): File? {
        val h = hash(key)
        return files().firstOrNull { it.name.startsWith("$h.") && parse(it.name) != null }
    }

    /**
     * The picture saved for [key] (marked as shown now), Miss if it was looked up recently and
     * not found, or null = never looked up (or too long ago: ask again).
     */
    @Synchronized
    fun get(key: String, maxAgeMs: Long, nowMs: Long = System.currentTimeMillis()): Hit? {
        val f = fileFor(key) ?: return null
        val (_, found, miss) = parse(f.name) ?: return null
        val limit = if (miss) minOf(maxAgeMs, MISS_MAX_AGE_MS) else maxAgeMs
        if (nowMs - found > limit) {
            f.delete()
            return null
        }
        if (miss) return Hit.Miss
        val bytes = try { f.readBytes() } catch (e: Exception) { return null }
        f.setLastModified(nowMs)
        return Hit.Picture(bytes)
    }

    /** Saves a found picture (or, with null, "not found") for [key]. */
    @Synchronized
    fun put(key: String, picture: ByteArray?, nowMs: Long = System.currentTimeMillis()) {
        dir.mkdirs()
        fileFor(key)?.delete()
        val name = hash(key) + "." + (nowMs / 1000) + if (picture != null) ".img" else ".miss"
        val tmp = File(dir, "$name.tmp")
        try {
            tmp.writeBytes(picture ?: ByteArray(0))
            val f = File(dir, name)
            if (tmp.renameTo(f)) f.setLastModified(nowMs) else tmp.delete()
        } catch (e: Exception) {
            tmp.delete()
        }
    }

    /** Trims the folder to the limits (and removes leftovers that aren't ours). */
    @Synchronized
    fun trim(maxBytes: Long, maxAgeMs: Long, nowMs: Long = System.currentTimeMillis()) {
        val entries = ArrayList<Entry>()
        for (f in files()) {
            val p = parse(f.name)
            if (p == null) { f.delete(); continue }
            entries += Entry(f.name, f.length(), p.second, f.lastModified(), p.third)
        }
        for (name in plan(entries, maxBytes, maxAgeMs, nowMs)) File(dir, name).delete()
    }

    /** Bytes used by the saved pictures. */
    fun sizeBytes(): Long = files().sumOf { it.length() }

    /** Number of saved pictures (not counting "not found" marks). */
    fun count(): Int = files().count { parse(it.name)?.third == false }

    @Synchronized
    fun clear() {
        for (f in files()) f.delete()
    }
}
