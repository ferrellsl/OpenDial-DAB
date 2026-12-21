package io.github.ferrellsl.opendialdab

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class CoverArtTextTest {

    private fun q(artist: String, title: String) = CoverArtText.clean(artist, title)

    @Test fun versionMarksAreRemoved() {
        assertEquals("Leave the Door Open", q("Bruno Mars", "Leave the Door Open (Radio Edit)")!!.title)
        assertEquals("One Kiss", q("Calvin Harris", "One Kiss [Clean]")!!.title)
        assertEquals("Mr. Brightside", q("The Killers", "Mr. Brightside - Radio Edit")!!.title)
        assertEquals("Here Comes the Sun", q("The Beatles", "Here Comes the Sun - Remastered 2009")!!.title)
        assertEquals("Levitating", q("Dua Lipa", "Levitating (feat. DaBaby) [Explicit]")!!.title)
        assertEquals("Stay", q("The Kid LAROI", "Stay (with Justin Bieber)")!!.title)
        assertEquals("Hotel California", q("Eagles", "Hotel California (Live) (2013 Remaster)")!!.title)
    }

    @Test fun songNamesInBracketsStay() {
        assertEquals("(I Can't Get No) Satisfaction", q("The Rolling Stones", "(I Can't Get No) Satisfaction")!!.title)
        assertEquals("Love (Is All Around)", q("Somebody", "Love (Is All Around)")!!.title)
    }

    @Test fun featuringIsRemoved() {
        assertEquals("Calvin Harris", q("Calvin Harris feat. Dua Lipa", "One Kiss")!!.artist)
        assertEquals("Post Malone", q("Post Malone ft Swae Lee", "Sunflower")!!.artist)
        assertEquals("Sunflower", q("Post Malone", "Sunflower featuring Swae Lee")!!.title)
        assertEquals("Ft. Lauderdale", q("Someone", "Ft. Lauderdale")!!.title)      // not "feat."
        assertEquals("Simon & Garfunkel", q("Simon & Garfunkel", "The Boxer")!!.artist)
    }

    @Test fun allCapsIsFixed() {
        val x = q("BRUNO MARS", "LEAVE THE DOOR OPEN (RADIO EDIT)")!!
        assertEquals("Bruno Mars", x.artist)
        assertEquals("Leave The Door Open", x.title)
        assertEquals("Don't Stop Believin'", CoverArtText.fixCaps("DON'T STOP BELIEVIN'"))
        assertEquals("Ac/Dc", CoverArtText.fixCaps("AC/DC"))
        assertEquals("deadmau5", CoverArtText.fixCaps("deadmau5"))
    }

    @Test fun htmlAndSpaces() {
        val x = q("  Florence  &amp; the Machine ", "Dog Days Are Over")!!
        assertEquals("Florence & the Machine", x.artist)
        assertEquals("Don't Start Now", q("Dua Lipa", "Don’t Start Now")!!.title)
    }

    @Test fun titleByArtist() {
        val x = q("", "Hotel California by Eagles")!!
        assertEquals("Eagles", x.artist)
        assertEquals("Hotel California", x.title)
    }

    @Test fun notSongs() {
        assertNull(q("", "Hotel California"))
        assertNull(q("Bruno Mars", ""))
        assertNull(q("KDKB", "Advertisement"))
        assertNull(q("KDKB", "KDKB"))
        assertNull(q("Unknown", "Track 1"))
    }

    @Test fun keyIgnoresCaseAndPunctuation() {
        assertEquals(q("BRUNO MARS", "LEAVE THE DOOR OPEN")!!.key, q("Bruno Mars", "Leave the Door Open (Radio Edit)")!!.key)
        assertEquals(q("The Beatles", "Help!")!!.key, q("Beatles", "Help")!!.key)
        assertEquals(CoverArtText.loose("Beyonce"), CoverArtText.loose("Beyoncé"))
    }

    @Test fun matching() {
        assertTrue(CoverArtText.sameArtist("Eagles", "The Eagles"))
        assertTrue(CoverArtText.sameArtist("Calvin Harris", "Calvin Harris & Dua Lipa"))
        assertFalse(CoverArtText.sameArtist("Eagles", "Beatles"))
        assertTrue(CoverArtText.sameTitle("Mr. Brightside", "Mr Brightside (Radio Edit)"))
        assertTrue(CoverArtText.sameTitle("Leave The Door Open", "Leave the Door Open"))
        assertFalse(CoverArtText.sameTitle("Stay", "Stayin' Alive"))
        assertFalse(CoverArtText.sameArtist("Bruno Mars", "Karaoke Hits Band"))
    }
}
