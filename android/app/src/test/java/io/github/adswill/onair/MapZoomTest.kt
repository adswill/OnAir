// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

package io.github.adswill.onair

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class MapZoomTest {
    @Test fun walkMapStartZoomSurvivesTheFirstGesture() {
        // the walk-around DF map starts at 17; a gesture that does not change the scale must keep it (#777: it snapped to 12)
        assertEquals(17f, clampMapZoom(17f), 0f)
        assertEquals(17, mapTileZoom(17f))
    }
    @Test fun zoomIsLimitedToTheTileServersRange() {
        assertEquals(MAP_MAX_ZOOM, clampMapZoom(25f), 0f)
        assertEquals(MAP_MIN_ZOOM, clampMapZoom(0f), 0f)
        assertTrue(mapTileZoom(30f) <= 19)
        assertEquals(12, mapTileZoom(12.9f))
    }
}
