// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

package io.github.adswill.onair.ui

import io.github.adswill.onair.engine.DrmSvc
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class DrmSvcTest {
    @Test fun parsesServiceLines() {
        val l = DrmSvc.parse("0\t1\tRadio One\txHE-AAC 24 kHz\n1\t1\tRadio Two\tAAC\n2\t0\tJournaline\t")
        assertEquals(3, l.size)
        assertEquals("Radio Two", l[1].label)
        assertEquals(1, l[1].id)
        assertTrue(l[0].audio)
        assertFalse(l[2].audio)
        assertEquals("", l[2].codec)
    }
    @Test fun skipsBadLinesAndEmpty() {
        assertTrue(DrmSvc.parse("").isEmpty())
        assertEquals(1, DrmSvc.parse("x\t1\tbad\n3\t1\tgood").size)
    }
}
