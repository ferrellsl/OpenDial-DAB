package io.github.ferrellsl.opendialdab

import org.json.JSONObject
import java.io.ByteArrayOutputStream
import java.net.HttpURLConnection
import java.net.URL
import java.net.URLEncoder

/**
 * Cover art online, part 2: asks the catalogs for a song's cover. Plain Kotlin + java.net +
 * org.json (no Android), so it runs in a unit test and ports to the other versions.
 *
 *   1. iTunes Search API (no key): best match by artist + title, its artwork at 600x600.
 *   2. Nothing there -> MusicBrainz (the recording's release groups), then the Cover Art
 *      Archive's front cover of the best one. MusicBrainz asks for at most 1 request a second
 *      and a User-Agent that says who we are: both kept here.
 *
 * Every call blocks (run it on a background thread) and gives up quickly: short timeouts,
 * a size limit, and any error = null.
 */
class CoverArtLookup(private val userAgent: String) {

    companion object {
        private const val CONNECT_MS = 5000
        private const val READ_MS = 8000
        private const val MAX_JSON = 512 * 1024
        private const val MAX_PICTURE = 3 * 1024 * 1024
        private const val MB_GAP_MS = 1100L                  // MusicBrainz: 1 request/s, with room
        private const val MAX_COVER_TRIES = 3                // Cover Art Archive requests per song

        // Albums that are seldom the song's own cover.
        private val POOR_ALBUM = Regex("karaoke|tribute|made famous|in the style of|cover version|workout|lullaby|8-bit",
            RegexOption.IGNORE_CASE)

        @Volatile private var lastMusicBrainzMs = 0L
    }

    /**
     * True when a request failed (no network, timeout, server error) rather than finding
     * nothing: then "not found" shouldn't be remembered, the song is asked again next time.
     */
    @Volatile var failed = false
        private set

    // The HTTP status of the last request (-1 = no answer).
    @Volatile private var lastCode = -1

    /** What was found, and where (for the log). */
    class Found(val picture: ByteArray, val source: String)

    /** The cover for [q], or null. */
    fun find(q: CoverArtText.Query): Found? =
        try { itunes(q) } catch (e: Exception) { failed = true; null }
            ?: try { musicBrainz(q) } catch (e: Exception) { failed = true; null }

    // ---------------------------------------------------------------- iTunes

    fun itunes(q: CoverArtText.Query): Found? {
        val term = enc("${q.artist} ${q.title}")
        val json = getText("https://itunes.apple.com/search?term=$term&media=music&entity=song&limit=15") ?: return null
        val results = JSONObject(json).optJSONArray("results") ?: return null
        var best: JSONObject? = null
        var bestScore = -1
        for (i in 0 until results.length()) {
            val r = results.optJSONObject(i) ?: continue
            val artist = r.optString("artistName")
            val title = r.optString("trackName")
            val art = r.optString("artworkUrl100")
            if (art.isEmpty() || !CoverArtText.sameArtist(q.artist, artist) || !CoverArtText.sameTitle(q.title, title)) continue
            var score = 10
            if (CoverArtText.loose(artist) == CoverArtText.loose(q.artist)) score += 4
            if (CoverArtText.loose(CoverArtText.cleanTitle(title)) == CoverArtText.loose(q.title)) score += 4
            val album = r.optString("collectionName")
            if (POOR_ALBUM.containsMatchIn(album)) score -= 8
            if (album.contains("Greatest Hits", true) || album.contains("Best of", true)) score -= 1
            if (r.optString("collectionArtistName").contains("Various", true)) score -= 2
            if (score > bestScore) { best = r; bestScore = score }
        }
        val url100 = best?.optString("artworkUrl100") ?: return null
        // ".../source/100x100bb.jpg" -> ".../source/600x600bb.jpg"
        val url600 = url100.replace(Regex("/\\d+x\\d+bb\\."), "/600x600bb.")
        val picture = getPicture(url600) ?: getPicture(url100) ?: return null
        return Found(picture, "iTunes")
    }

    // ---------------------------------------------------------------- MusicBrainz + Cover Art Archive

    fun musicBrainz(q: CoverArtText.Query): Found? {
        val query = enc("recording:\"${lucene(q.title)}\" AND artist:\"${lucene(q.artist)}\"")
        val json = musicBrainzGet("https://musicbrainz.org/ws/2/recording/?query=$query&fmt=json&limit=10") ?: return null
        val recordings = JSONObject(json).optJSONArray("recordings") ?: return null

        // Release groups of the matching recordings, best first: the score MusicBrainz gave,
        // albums and singles before compilations, official releases first.
        data class Candidate(val id: String, val score: Int)
        val candidates = LinkedHashMap<String, Int>()
        for (i in 0 until recordings.length()) {
            val rec = recordings.optJSONObject(i) ?: continue
            if (rec.optInt("score") < 80) continue
            if (!CoverArtText.sameTitle(q.title, rec.optString("title"))) continue
            val credit = rec.optJSONArray("artist-credit")
            val artist = buildString {
                if (credit != null) for (j in 0 until credit.length()) {
                    val c = credit.optJSONObject(j) ?: continue
                    append(c.optString("name")).append(c.optString("joinphrase"))
                }
            }
            if (!CoverArtText.sameArtist(q.artist, artist)) continue
            val releases = rec.optJSONArray("releases") ?: continue
            for (j in 0 until releases.length()) {
                val rel = releases.optJSONObject(j) ?: continue
                val group = rel.optJSONObject("release-group") ?: continue
                val id = group.optString("id").ifEmpty { continue }
                var score = rec.optInt("score")
                when (group.optString("primary-type")) { "Album" -> score += 20; "Single", "EP" -> score += 15 }
                val secondary = group.optJSONArray("secondary-types")
                if (secondary != null && secondary.length() > 0) score -= 25          // Compilation, Live, Soundtrack...
                if (rel.optString("status") == "Official") score += 5
                if (POOR_ALBUM.containsMatchIn(rel.optString("title"))) score -= 40
                if (score > (candidates[id] ?: Int.MIN_VALUE)) candidates[id] = score
            }
        }
        val best = candidates.entries.map { Candidate(it.key, it.value) }.sortedByDescending { it.score }
        for (c in best.take(MAX_COVER_TRIES)) {
            // 500 px is the closest size the Cover Art Archive keeps to 600; it redirects to archive.org.
            val picture = getPicture("https://coverartarchive.org/release-group/${c.id}/front-500") ?: continue
            return Found(picture, "MusicBrainz")
        }
        return null
    }

    private fun musicBrainzGet(url: String): String? {
        synchronized(CoverArtLookup::class.java) {
            val wait = lastMusicBrainzMs + MB_GAP_MS - System.currentTimeMillis()
            if (wait > 0) Thread.sleep(wait)
            try {
                val text = getText(url)
                if (text != null || lastCode != 503) return text
                // "busy" (their global limit, Retry-After: 1): one more try, a little later
                Thread.sleep(2 * MB_GAP_MS)
                return getText(url)?.also { failed = false }
            } finally {
                lastMusicBrainzMs = System.currentTimeMillis()
            }
        }
    }

    // ---------------------------------------------------------------- HTTP

    private fun enc(s: String) = URLEncoder.encode(s, "UTF-8")

    /** Quotes and backslashes would end a Lucene phrase early. */
    private fun lucene(s: String) = s.replace("\\", " ").replace("\"", " ")

    private fun getText(url: String): String? = get(url, MAX_JSON)?.toString(Charsets.UTF_8)

    /** A JPEG or PNG, else null (an error page is not a picture). */
    private fun getPicture(url: String): ByteArray? {
        val b = get(url, MAX_PICTURE) ?: return null
        val jpeg = b.size > 3 && b[0] == 0xFF.toByte() && b[1] == 0xD8.toByte()
        val png = b.size > 8 && b[0] == 0x89.toByte() && b[1] == 'P'.code.toByte() && b[2] == 'N'.code.toByte()
        return if (jpeg || png) b else null
    }

    private fun get(url: String, limit: Int, redirects: Int = 4): ByteArray? {
        val conn = URL(url).openConnection() as HttpURLConnection
        try {
            conn.connectTimeout = CONNECT_MS
            conn.readTimeout = READ_MS
            conn.instanceFollowRedirects = false
            conn.setRequestProperty("User-Agent", userAgent)
            conn.setRequestProperty("Accept", "application/json, image/*")
            lastCode = -1
            val code = conn.responseCode
            lastCode = code
            if (code in 300..399 && redirects > 0) {
                val next = conn.getHeaderField("Location") ?: return null
                val target = URL(URL(url), next)
                if (target.protocol != "https") return null
                return get(target.toString(), limit, redirects - 1)
            }
            if (code != 200) {
                if (code != 404) failed = true                // 404 = the archive has no such cover
                return null
            }
            if (conn.contentLengthLong > limit) return null
            conn.inputStream.use { input ->
                val out = ByteArrayOutputStream()
                val buf = ByteArray(16 * 1024)
                while (true) {
                    val n = input.read(buf)
                    if (n < 0) break
                    out.write(buf, 0, n)
                    if (out.size() > limit) return null
                }
                return out.toByteArray()
            }
        } catch (e: Exception) {
            failed = true
            return null
        } finally {
            conn.disconnect()
        }
    }
}
