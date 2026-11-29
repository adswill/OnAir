// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

package io.github.adswill.onair.watch

import io.github.adswill.onair.model.ResultTable
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class WatchLogicTest {
    private val air = ResultTable("Aircraft", listOf("ICAO", "Callsign", "Dist km", "Freq MHz"), listOf(listOf("4CA1B2", "RYR12AB", "12 km", "1090.0"), listOf("A1B2C3", "UAL1", "40 km", "1090.0")))

    @Test fun termsRoundTripAndDropJunk() {
        val l = listOf(WatchTerm(WatchKind.AIRCRAFT, "4CA1B2"), WatchTerm(WatchKind.PAGER, "fire"))
        assertEquals(l, WatchTerm.parse(WatchTerm.encode(l)))
        assertEquals(1, WatchTerm.parse("bogus|x\nnopipe\nham|  \nham|DL1ABC").size)
    }

    @Test fun idMatchesWholeCellIgnoringCase() {
        assertEquals(1, WatchMatcher.find(listOf(air), listOf(WatchTerm(WatchKind.AIRCRAFT, "4ca1b2"))).size)
        assertEquals(0, WatchMatcher.find(listOf(air), listOf(WatchTerm(WatchKind.AIRCRAFT, "4CA1"))).size)
    }

    @Test fun pagerKeywordMatchesInsideText() {
        val t = ResultTable("Pages", listOf("Capcode", "Message"), listOf(listOf("1234567", "Structure FIRE at the mill")))
        assertEquals(1, WatchMatcher.find(listOf(t), listOf(WatchTerm(WatchKind.PAGER, "fire"))).size)
    }

    @Test fun frequencyMatchesOnlyFreqColumnsWithinTolerance() {
        assertEquals(1, WatchMatcher.find(listOf(air), listOf(WatchTerm(WatchKind.FREQUENCY, "1090.003"))).size)
        assertEquals(0, WatchMatcher.find(listOf(air), listOf(WatchTerm(WatchKind.FREQUENCY, "1090.02"))).size)
        assertEquals(0, WatchMatcher.find(listOf(air), listOf(WatchTerm(WatchKind.FREQUENCY, "12"))).size)   // "12 km" is not in a freq column
    }

    @Test fun disabledKindIsSkipped() {
        val t = listOf(WatchTerm(WatchKind.AIRCRAFT, "4CA1B2"))
        assertEquals(0, WatchMatcher.find(listOf(air), t, WatchKind.ALL and WatchKind.AIRCRAFT.bit.inv()).size)
    }

    @Test fun quietHoursWrapOverMidnight() {
        assertTrue(QuietHours.isQuiet(22 * 60, 7 * 60, 23 * 60))
        assertTrue(QuietHours.isQuiet(22 * 60, 7 * 60, 6 * 60 + 59))
        assertFalse(QuietHours.isQuiet(22 * 60, 7 * 60, 7 * 60))
        assertFalse(QuietHours.isQuiet(22 * 60, 7 * 60, 12 * 60))
        assertTrue(QuietHours.isQuiet(9 * 60, 17 * 60, 9 * 60))
        assertFalse(QuietHours.isQuiet(9 * 60, 17 * 60, 17 * 60))
        assertFalse(QuietHours.isQuiet(8 * 60, 8 * 60, 8 * 60))
    }

    @Test fun limiterOnePerItemThenBurstDigest() {
        val l = AlertRateLimiter(itemGapMs = 600_000, burstMax = 3, burstWindowMs = 300_000)
        assertEquals(AlertRateLimiter.Decision.SEND, l.offer("a", 0))
        assertEquals(AlertRateLimiter.Decision.SUPPRESS, l.offer("a", 100_000))
        assertEquals(AlertRateLimiter.Decision.SEND, l.offer("b", 1_000))
        assertEquals(AlertRateLimiter.Decision.SEND, l.offer("c", 2_000))
        assertEquals(AlertRateLimiter.Decision.DIGEST, l.offer("d", 3_000))
        assertEquals(AlertRateLimiter.Decision.SEND, l.offer("e", 400_000))     // the burst window passed
        assertEquals(AlertRateLimiter.Decision.SEND, l.offer("a", 700_000))     // the item gap passed
    }

    @Test fun titleSaysWhatAndWhereAndFitsTheWatch() {
        val hit = WatchHit(WatchTerm(WatchKind.AIRCRAFT, "4CA1B2"), air.cols, air.rows[0])
        assertEquals("ICAO 4CA1B2 overhead 12 km", WatchText.title("ICAO", "4CA1B2", WatchText.where(hit, "ADS-B", "overhead")))
        assertEquals("Ship 211234560 ADS-B", WatchText.title("Ship", "211234560", "ADS-B"))
        val long = WatchText.title("Pager", "a".repeat(80), "")
        assertEquals(WatchText.TITLE_MAX, long.length)
        assertTrue(long.endsWith("…"))
    }

    @Test fun bodyListsModeFrequencyAndFilledCells() {
        val hit = WatchHit(WatchTerm(WatchKind.AIRCRAFT, "X"), listOf("ICAO", "Callsign", "Dist km"), listOf("4CA1B2", "", "12 km"))
        assertEquals("ADS-B  ·  1090.0000 MHz\nICAO: 4CA1B2\nDist km: 12 km", WatchText.body("ADS-B", 1090.0, hit))
        assertEquals("ADS-B", WatchText.where(WatchHit(hit.term, listOf("ICAO"), listOf("4CA1B2")), "ADS-B", "overhead"))
    }
}
