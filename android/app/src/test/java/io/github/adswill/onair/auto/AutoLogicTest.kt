// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

package io.github.adswill.onair.auto

import io.github.adswill.onair.model.FmInfo
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class AutoLogicTest {
    private val names = { i: Int -> "mode$i" }
    private fun kids(parent: String, fav: Set<Int> = emptySet(), f: (Int) -> Double = { 0.0 }) =
        AutoLogic.children(parent, fav, names, f, "Favourites", "All radio")

    @Test fun rootHasOnlyAllRadioWithoutFavourites() {
        assertEquals(listOf(AutoLogic.RADIO), kids(AutoLogic.ROOT)!!.map { it.id })
    }

    @Test fun rootListsFavouritesFirstWhenThereAreSome() {
        val r = kids(AutoLogic.ROOT, setOf(10))!!
        assertEquals(listOf(AutoLogic.FAVOURITES, AutoLogic.RADIO), r.map { it.id })
        assertTrue(r.all { it.browsable })
    }

    @Test fun favouritesKeepOnlyRadioModes() {
        // 30 is not a radio mode (it is a favourite in the app but not for the car)
        assertEquals(listOf(AutoLogic.modeId(10), AutoLogic.modeId(9)), kids(AutoLogic.FAVOURITES, setOf(30, 9, 10))!!.map { it.id })
    }

    @Test fun radioFolderListsEveryBroadcastMode() {
        val r = kids(AutoLogic.RADIO)!!
        assertEquals(AutoLogic.RADIO_MODES.map { AutoLogic.modeId(it) }, r.map { it.id })
        assertTrue(r.none { it.browsable })
    }

    @Test fun unknownFolderIsNull() = assertNull(kids("onair:nope"))

    @Test fun radioRowShowsLastFrequency() {
        val r = kids(AutoLogic.RADIO) { if (it == 10) 93.9 else 0.0 }!!
        assertEquals("93.9 MHz", r.first { it.id == AutoLogic.modeId(10) }.subtitle)
        assertEquals("", r.first { it.id == AutoLogic.modeId(9) }.subtitle)
    }

    @Test fun mediaIdRoundTrip() {
        assertEquals(10, AutoLogic.modeOf(AutoLogic.modeId(10)))
        assertNull(AutoLogic.modeOf(AutoLogic.modeId(30)))
        assertNull(AutoLogic.modeOf("onair:mode:x"))
        assertNull(AutoLogic.modeOf("other"))
    }

    @Test fun frequencyText() {
        assertEquals("", AutoLogic.frequency(0.0))
        assertEquals("693 kHz", AutoLogic.frequency(0.693))
        assertEquals("98.5 MHz", AutoLogic.frequency(98.5))
        assertEquals("225.648 MHz", AutoLogic.frequency(225.648))
        assertEquals("6.095 MHz", AutoLogic.frequency(6.095))
    }

    @Test fun neighbourWrapsOverFavourites() {
        val fav = setOf(10, 12)
        assertEquals(12, AutoLogic.neighbour(10, fav, +1))
        assertEquals(10, AutoLogic.neighbour(12, fav, +1))
        assertEquals(12, AutoLogic.neighbour(10, fav, -1))
    }

    @Test fun neighbourWithoutFavouritesUsesAllRadiosAndEntersFromOutside() {
        val all = AutoLogic.RADIO_MODES
        assertEquals(all[1], AutoLogic.neighbour(all[0], emptySet(), +1))
        assertEquals(all.last(), AutoLogic.neighbour(all[0], emptySet(), -1))
        assertEquals(all[0], AutoLogic.neighbour(30, emptySet(), +1))
        assertEquals(all.last(), AutoLogic.neighbour(30, emptySet(), -1))
    }

    @Test fun playTarget() {
        assertEquals(9, AutoLogic.playTarget(9, setOf(10)))
        assertEquals(12, AutoLogic.playTarget(30, setOf(12, 11)))
        assertEquals(AutoLogic.RADIO_MODES.first(), AutoLogic.playTarget(30, emptySet()))
    }

    @Test fun fmShowsStationNameAndRadioText() {
        val fm = FmInfo(ps = " NOOR ", rt = "Now: a song ", rdsSync = true, stereo = true, pi = 1, pty = "Pop")
        val n = AutoLogic.nowPlaying("FM", 93.9, fm, "")
        assertEquals("NOOR", n.title)
        assertEquals("Now: a song", n.artist)
        assertEquals("FM · 93.9 MHz", n.subtitle)
    }

    @Test fun fmWithoutRadioTextFallsBackToProgrammeType() {
        val n = AutoLogic.nowPlaying("FM", 93.9, FmInfo("NOOR", "", true, true, 1, "Pop"), "")
        assertEquals("Pop", n.artist)
    }

    @Test fun fmWithoutRdsShowsModeAndFrequency() {
        val n = AutoLogic.nowPlaying("FM", 100.0, FmInfo("", "", false, false, 0, ""), "")
        assertEquals("FM", n.title)
        assertEquals("100.0 MHz", n.subtitle)
        assertEquals("", n.artist)
    }

    @Test fun otherModesUseTheFirstSummaryLine() {
        val n = AutoLogic.nowPlaying("DAB / DAB+", 225.648, null, "Ensemble X, 12 services\nsecond line")
        assertEquals("DAB / DAB+", n.title)
        assertEquals("Ensemble X, 12 services", n.artist)
        assertEquals("225.648 MHz", n.subtitle)
    }

    @Test fun longSummaryIsCut() = assertEquals(120, AutoLogic.nowPlaying("DRM", 6.095, null, "x".repeat(500)).artist.length)

    @Test fun callerCheck() {
        val own = "io.github.adswill.onair"
        assertTrue(AutoLogic.callerAllowed("com.google.android.projection.gearhead", 10123, own))
        assertTrue(AutoLogic.callerAllowed(own, 10100, own))
        assertTrue(AutoLogic.callerAllowed("anything", AutoLogic.SYSTEM_UID, own))
        assertFalse(AutoLogic.callerAllowed("com.evil.app", 10124, own))
        assertFalse(AutoLogic.callerAllowed(null, 10124, own))
    }
}
