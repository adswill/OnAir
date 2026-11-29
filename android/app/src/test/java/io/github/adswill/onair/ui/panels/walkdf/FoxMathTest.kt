// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

package io.github.adswill.onair.ui.panels.walkdf

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class FoxMathTest {
    private fun s(t: Long, lat: Double, lon: Double, db: Double, h: Double? = null) = Sample(t, lat, lon, h, db, 2)

    @Test fun toneRisesWithLevel() {
        val q = foxTone(-30.0, -30.0, 10.0); val m = foxTone(-10.0, -30.0, 10.0); val l = foxTone(10.0, -30.0, 10.0)
        assertEquals(300.0, q.pitchHz, 1e-6); assertEquals(1800.0, l.pitchHz, 1e-6)
        assertTrue(q.pitchHz < m.pitchHz && m.pitchHz < l.pitchHz)
        assertTrue(q.beepsPerSec < m.beepsPerSec && m.beepsPerSec < l.beepsPerSec)
        assertEquals(300.0, foxTone(-99.0, -30.0, 10.0).pitchHz, 1e-6)   // clamped
    }

    @Test fun strongestPicksTheMaximum() {
        assertNull(strongest(emptyList()))
        val t = listOf(s(1, 1.0, 1.0, -20.0), s(2, 2.0, 2.0, -3.0), s(3, 3.0, 3.0, -9.0))
        assertEquals(2.0, strongest(t)!!.lat, 0.0)
    }

    @Test fun saturationHint() {
        assertEquals(Saturation.OK, saturation(0.0, -20.0))
        assertEquals(Saturation.NEAR, saturation(0.0, -4.0))
        assertEquals(Saturation.CLIPPING, saturation(0.01, -20.0))
        assertEquals(Saturation.CLIPPING, saturation(0.0, -0.5))
    }

    @Test fun trailColoursRunColdToHot() {
        val (lo, hi) = levelSpan(listOf(-40.0, -30.0, -20.0, -10.0, 0.0))
        val cold = heatArgb((-40.0 - lo) / (hi - lo)); val hot = heatArgb((0.0 - lo) / (hi - lo))
        assertTrue((cold and 0xFF) > ((cold shr 16) and 0xFF))     // blue dominates cold
        assertTrue(((hot shr 16) and 0xFF) > (hot and 0xFF))       // red dominates hot
    }

    @Test fun bearingFromTurningInPlaceIsThePeakHeading() {
        // level peaks when the phone points at 130 degrees; one slow full turn
        val pts = (0 until 72).map { i -> val h = i * 5.0; h to (-10.0 - 0.01 * wrap180(h - 130.0).let { it * it } / 10.0) }
        val r = bearingFromSweep(pts)!!
        assertEquals(0.0, wrap180(r.bearingDeg - 130.0), 6.0)
        assertNull(bearingFromSweep(pts.filter { it.first in 100.0..160.0 }))   // not enough of a turn
    }

    @Test fun gpxHasTrackAndMarks() {
        val t = listOf(s(1000, 54.7, 25.3, -12.0), s(2000, 54.7001, 25.3001, -8.0))
        val g = toFoxGpx(t, listOf(FoxMark(2000, 54.7001, 25.3001, -8.0)))
        assertEquals(2, Regex("<trkpt ").findAll(g).count())
        assertEquals(1, Regex("<wpt ").findAll(g).count())
        assertTrue(g.contains("<name>Strongest</name>"))
        assertTrue(g.indexOf("<wpt ") < g.indexOf("<trk>"))
        assertTrue(g.trimEnd().endsWith("</gpx>"))
    }
}
