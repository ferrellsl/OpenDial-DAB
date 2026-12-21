package io.github.ferrellsl.opendialdab

import org.junit.Assume.assumeTrue
import org.junit.Test

/**
 * Real lookups against iTunes and MusicBrainz. Off by default (it needs the internet):
 *     gradlew :app:testDebugUnitTest --tests "*CoverArtLiveTest" -PcoverArtLive
 * Prints what each pair found; fails only if fewer than most of them find a cover.
 */
class CoverArtLiveTest {

    private val pairs = listOf(
        "BRUNO MARS" to "LEAVE THE DOOR OPEN (RADIO EDIT)",
        "Calvin Harris feat. Dua Lipa" to "One Kiss [Clean]",
        "The Killers" to "Mr. Brightside",
        "Eagles" to "Hotel California - 2013 Remaster",
        "Morgan Wallen" to "Last Night",
        "Tame Impala" to "The Less I Know The Better",
        "Fleetwood Mac" to "Dreams",
        "Linkin Park" to "In The End",
        "Bad Bunny" to "Tití Me Preguntó",
        "Glass Animals" to "Heat Waves",
        "Nirvana" to "Smells Like Teen Spirit",
        "ZZ TOP" to "LA GRANGE",
    )

    @Test fun lookups() {
        assumeTrue(System.getProperty("coverart.live") == "true")
        val agent = "OpenDial-DAB-test/0.5 ( https://github.com/ferrellsl/OpenDial-DAB )"
        var found = 0
        for ((artist, title) in pairs) {
            val q = CoverArtText.clean(artist, title)!!
            val t = System.currentTimeMillis()
            val lookup = CoverArtLookup(agent)
            val r = lookup.find(q)
            println("${q.artist} / ${q.title}: " +
                (r?.let { "${it.source} ${it.picture.size / 1024} KB" } ?: if (lookup.failed) "FAILED (network/busy)" else "not found") + " (${System.currentTimeMillis() - t} ms)")
            if (r != null) found++
        }
        // MusicBrainz path on its own, for one song
        for ((artist, title) in listOf("Fleetwood Mac" to "Dreams", "Tame Impala" to "The Less I Know The Better")) {
            val lookup = CoverArtLookup(agent)
            val mb = lookup.musicBrainz(CoverArtText.clean(artist, title)!!)
            println("MusicBrainz only, $artist / $title: " + (mb?.let { "${it.picture.size / 1024} KB" } ?: if (lookup.failed) "FAILED (network/busy)" else "not found"))
        }
        assert(found >= pairs.size - 2) { "only $found of ${pairs.size} found" }
    }
}
