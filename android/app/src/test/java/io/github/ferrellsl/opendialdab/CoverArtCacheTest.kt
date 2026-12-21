package io.github.ferrellsl.opendialdab

import io.github.ferrellsl.opendialdab.CoverArtCache.Companion.DAY_MS
import io.github.ferrellsl.opendialdab.CoverArtCache.Companion.MB
import io.github.ferrellsl.opendialdab.CoverArtCache.Entry
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertSame
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

class CoverArtCacheTest {

    @get:Rule val tmp = TemporaryFolder()

    private val now = 1_000 * DAY_MS

    private fun pic(name: String, mb: Long, foundDaysAgo: Long, shownDaysAgo: Long) =
        Entry(name, mb * MB, now - foundDaysAgo * DAY_MS, now - shownDaysAgo * DAY_MS, false)

    @Test fun nothingToDoUnderTheLimits() {
        val e = listOf(pic("a", 10, 1, 1), pic("b", 10, 2, 0))
        assertTrue(CoverArtCache.plan(e, 50 * MB, 30 * DAY_MS, now).isEmpty())
    }

    @Test fun sizeLimitDropsLeastRecentlyShown() {
        // 70 MB, limit 50: drop the two shown longest ago (c, then a), keep b and d.
        val e = listOf(pic("a", 10, 5, 4), pic("b", 20, 9, 1), pic("c", 15, 1, 6), pic("d", 25, 3, 0))
        assertEquals(setOf("c", "a"), CoverArtCache.plan(e, 50 * MB, 30 * DAY_MS, now))
    }

    @Test fun ageLimitCountsFromFoundNotShown() {
        // "a" was shown today but found 40 days ago: too old, look it up again.
        val e = listOf(pic("a", 1, 40, 0), pic("b", 1, 29, 29))
        assertEquals(setOf("a"), CoverArtCache.plan(e, 50 * MB, 30 * DAY_MS, now))
    }

    @Test fun ageThenSize() {
        val e = listOf(pic("old", 30, 31, 0), pic("x", 30, 1, 2), pic("y", 30, 1, 1))
        // old goes for age; then 60 MB > 50: x (shown longer ago) goes.
        assertEquals(setOf("old", "x"), CoverArtCache.plan(e, 50 * MB, 30 * DAY_MS, now))
    }

    @Test fun missesExpireAfterAWeek() {
        val e = listOf(Entry("m1", 0, now - 8 * DAY_MS, now, true), Entry("m2", 0, now - 6 * DAY_MS, now, true))
        assertEquals(setOf("m1"), CoverArtCache.plan(e, 50 * MB, 30 * DAY_MS, now))
        // with a shorter age limit, that one wins
        assertEquals(setOf("m1", "m2"), CoverArtCache.plan(e, 50 * MB, 5 * DAY_MS, now))
    }

    @Test fun filesPutGetTrimClear() {
        val dir = tmp.newFolder("cover_art")
        val c = CoverArtCache(dir)
        val t0 = System.currentTimeMillis()
        val a = ByteArray(600 * 1024) { 1 }
        val b = ByteArray(600 * 1024) { 2 }
        c.put("a|x", a, t0 - 3000)
        c.put("b|y", b, t0 - 2000)
        c.put("m|z", null, t0 - 1000)
        assertArrayEquals(a, (c.get("a|x", 30 * DAY_MS, t0) as CoverArtCache.Hit.Picture).bytes)  // "a" shown now
        assertSame(CoverArtCache.Hit.Miss, c.get("m|z", 30 * DAY_MS, t0))
        assertNull(c.get("never|seen", 30 * DAY_MS, t0))
        assertEquals(2, c.count())
        // 1 MB limit: one picture must go - "b", shown less recently than "a".
        c.trim(1 * MB, 30 * DAY_MS, t0)
        assertEquals(1, c.count())
        assertTrue(c.get("a|x", 30 * DAY_MS, t0) is CoverArtCache.Hit.Picture)
        assertNull(c.get("b|y", 30 * DAY_MS, t0))
        // too old -> asked again
        assertNull(c.get("a|x", 30 * DAY_MS, t0 + 31 * DAY_MS))
        c.clear()
        assertEquals(0L, c.sizeBytes())
    }
}
