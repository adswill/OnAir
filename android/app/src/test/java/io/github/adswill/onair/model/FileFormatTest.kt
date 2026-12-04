// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

package io.github.adswill.onair.model

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class FileFormatTest {
    // #741: the app's own recordings are .cs16 (16-bit complex); read as the default 8-bit they are noise and a scan finds nothing
    @Test fun aCs16RecordingIsSixteenBit() {
        assertEquals(FileFormat.CI16, FileFormat.guess("onair_atsc3_503.000MHz_10Msps_20261109-134033.cs16"))
        assertEquals(FileFormat.CI16, FileFormat.guess("CAPTURE.CS16"))
    }

    @Test fun otherExtensionsKeepTheirFormat() {
        assertEquals(FileFormat.CS8, FileFormat.guess("onair_dtmb_474.000MHz_10Msps_20261123-104841.cs8"))
        assertEquals(FileFormat.CU8, FileFormat.guess("a.cu8"))
        assertEquals(FileFormat.CF32, FileFormat.guess("a.cfile"))
        assertEquals(FileFormat.CI16, FileFormat.guess("a.ci16"))
        assertNull(FileFormat.guess("a.bin"))
    }

    @Test fun theRateComesFromTheName() {
        assertEquals(10e6, FileFormat.rateFromName("onair_atsc3_503.000MHz_10Msps_20261109-134033.cs16")!!, 0.0)
        assertEquals(2.4e6, FileFormat.rateFromName("x_2,4Msps.cu8")!!, 1e-6)
        assertEquals(250e3, FileFormat.rateFromName("x 250 ksps.cs8")!!, 1e-6)
        assertNull(FileFormat.rateFromName("capture.cs8"))
    }
}
