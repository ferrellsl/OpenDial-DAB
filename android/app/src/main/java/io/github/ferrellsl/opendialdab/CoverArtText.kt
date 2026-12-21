package io.github.ferrellsl.opendialdab

/**
 * Cover art online, part 1: turns what a station sends as artist and title into something a
 * music catalog can find. Plain Kotlin, no Android, so it can be unit-tested and copied to the
 * Windows/Linux version as it is (OpenDial-DAB: engine/cover/coverart.cpp, from OpenDial).
 *
 *   "BRUNO MARS"  /  "LEAVE THE DOOR OPEN (RADIO EDIT)"   ->  Bruno Mars / Leave The Door Open
 *   "Calvin Harris feat. Dua Lipa" / "One Kiss [Clean]"    ->  Calvin Harris / One Kiss
 *   "" / "Hotel California by Eagles"                      ->  Eagles / Hotel California
 */
object CoverArtText {

    /** What to search for. [key] names the song in the cache: lowercase, no punctuation. */
    data class Query(val artist: String, val title: String) {
        val key: String get() = loose(artist) + "|" + loose(title)
    }

    // Words that mark a bracketed or dashed part of a title as a version, not the song's name:
    // "(Radio Edit)", "[Clean]", "- Remastered 2011", "(feat. Dua Lipa)", "(Live at Wembley)".
    private val VERSION_WORDS = Regex(
        "\\b(radio|edit|clean|explicit|dirty|remaster(ed)?|version|mix|remix|live|acoustic|" +
        "single|album|extended|instrumental|mono|stereo|demo|edition|deluxe|bonus|" +
        "feat|ft|featuring|with|prod|original|re-?recorded|taylor'?s|from|soundtrack|anniversary|\\d{4})\\b",
        RegexOption.IGNORE_CASE)

    // A bracketed part at the end: "(...)" or "[...]" or "{...}".
    private val TRAILING_BRACKETS = Regex("\\s*[(\\[{][^()\\[\\]{}]*[)\\]}]\\s*$")

    // " - Radio Edit", " – 2011 Remaster" at the end.
    private val TRAILING_DASH = Regex("\\s+[-–—]\\s+([^-–—]+)$")

    // "feat. X", "ft X", "featuring X" (and what follows) in an artist or a title.
    private val FEATURING = Regex("\\s*[(\\[]?\\s*\\b(feat\\.?|ft\\.?|featuring)\\s.*$", RegexOption.IGNORE_CASE)

    // Titles that are not songs: what stations send between songs.
    private val NOT_A_SONG = Regex(
        "^(advertisement|commercial|commercial break|station id|sweeper|promo|news|weather|traffic|" +
        "unknown|untitled|n/?a|none|hd radio|now playing|stay tuned|be right back)$",
        RegexOption.IGNORE_CASE)

    /** The query for [artist] and [title], or null when they can't name a song. */
    fun clean(artist: String, title: String): Query? {
        var a = tidy(artist)
        var t = tidy(title)
        // "Hotel California by Eagles" with no artist
        if (a.isEmpty()) {
            val by = Regex("^(.+?)\\s+by\\s+(.+)$", RegexOption.IGNORE_CASE).find(t)
            if (by != null) {
                t = by.groupValues[1]
                a = by.groupValues[2]
            }
        }
        a = cleanArtist(a)
        t = cleanTitle(t)
        if (a.isEmpty() || t.isEmpty()) return null
        if (NOT_A_SONG.matches(t) || NOT_A_SONG.matches(a)) return null
        if (loose(a) == loose(t)) return null            // "KDKB" / "KDKB": the station's name twice
        return Query(fixCaps(a), fixCaps(t))
    }

    fun cleanArtist(artist: String): String {
        var a = tidy(artist)
        a = dropFeaturing(a)
        a = a.replace(TRAILING_BRACKETS, "")
        return a.trim().trimEnd(',', '&', '/', '-').trim()
    }

    fun cleanTitle(title: String): String {
        var t = tidy(title)
        // Peel version marks off the end, one at a time: "Song (feat. X) [Radio Edit]".
        while (true) {
            val before = t
            TRAILING_BRACKETS.find(t)?.let { m ->
                val inner = m.value.trim().drop(1).dropLast(1)
                if (VERSION_WORDS.containsMatchIn(inner) && m.range.first > 0) t = t.substring(0, m.range.first)
            }
            TRAILING_DASH.find(t)?.let { m ->
                if (VERSION_WORDS.containsMatchIn(m.groupValues[1]) && m.range.first > 0) t = t.substring(0, m.range.first)
            }
            t = dropFeaturing(t).trim()
            if (t == before) break
        }
        return t.trim().trimEnd('-', '–', '—', ',').trim()
    }

    /** Cuts "feat. X" and what follows, unless it is the whole name ("Ft. Lauderdale"). */
    private fun dropFeaturing(s: String): String {
        val m = FEATURING.find(s) ?: return s
        return if (m.range.first > 0) s.substring(0, m.range.first) else s
    }

    /** Decodes the usual HTML leftovers and squeezes spaces. */
    fun tidy(s: String): String =
        s.replace("&amp;", "&").replace("&quot;", "\"").replace("&#39;", "'").replace("&apos;", "'")
            .replace('’', '\'').replace('‘', '\'').replace('“', '"').replace('”', '"')
            .replace(Regex("\\s+"), " ").trim()

    /** "LEAVE THE DOOR OPEN" -> "Leave The Door Open"; text with any lowercase stays as it is. */
    fun fixCaps(s: String): String {
        if (s.none { it.isLetter() } || s.any { it.isLowerCase() }) return s
        val sb = StringBuilder(s.length)
        var startOfWord = true
        for (c in s) {
            if (c.isLetter()) {
                sb.append(if (startOfWord) c else c.lowercaseChar())
                startOfWord = false
            } else {
                sb.append(c)
                // "DON'T" -> "Don't", not "Don'T"
                startOfWord = c != '\''
            }
        }
        return sb.toString()
    }

    /**
     * For comparing names: lowercase, accents and punctuation gone, "&" = "and",
     * a leading "The " dropped. "The Beatles" = "beatles", "Beyoncé" = "beyonce".
     */
    fun loose(s: String): String {
        val n = java.text.Normalizer.normalize(s.lowercase(), java.text.Normalizer.Form.NFD)
            .replace(Regex("\\p{M}+"), "")
            .replace("&", " and ")
            .replace(Regex("[^\\p{L}\\p{N}]+"), " ")
            .trim()
        return n.removePrefix("the ").replace(" ", "")
    }

    /** Is [found] (a catalog's name) the same as [wanted] (the station's), give or take versions? */
    fun sameTitle(wanted: String, found: String): Boolean {
        val w = loose(cleanTitle(wanted))
        val f = loose(cleanTitle(found))
        if (w.isEmpty() || f.isEmpty()) return false
        return w == f || (w.length >= 6 && f.startsWith(w)) || (f.length >= 6 && w.startsWith(f))
    }

    /** Same artist? "Calvin Harris" matches "Calvin Harris & Dua Lipa"; "Eagles" matches "The Eagles". */
    fun sameArtist(wanted: String, found: String): Boolean {
        val w = loose(cleanArtist(wanted))
        val f = loose(cleanArtist(found))
        if (w.isEmpty() || f.isEmpty()) return false
        return w == f || (w.length >= 4 && f.contains(w)) || (f.length >= 4 && w.contains(f))
    }
}
