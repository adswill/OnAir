// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

package io.github.adswill.onair.data

import org.junit.Assert.assertEquals
import org.junit.Test

class CodecImportOrderTest {
    // #743: libswresample (and libavcodec) are refused when stored before the libavutil they need
    @Test fun ffmpegLibrariesAreStoredInDependencyOrder() {
        val files = listOf("libavcodec.so.61", "libswresample.so.5", "libavutil.so.59")
        assertEquals(listOf("libavutil.so.59", "libswresample.so.5", "libavcodec.so.61"), files.sortedBy { CodecImport.loadRank(it) })
    }
}
