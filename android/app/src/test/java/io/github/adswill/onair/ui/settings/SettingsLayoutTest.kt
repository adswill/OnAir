package io.github.adswill.onair.ui.settings

import org.junit.Assert.assertEquals
import org.junit.Test

class SettingsLayoutTest {
    @Test fun unsortedGroupsGetOneHeaderEachAndUniqueKeys() {
        // groups arrive out of order (e.g. group 2 after group 5, as in the real list) and with equal titles
        val rows = SettingsLayout.rows(listOf(0, 1, 5, 5, 2, 6, 3, 6, 6, 2, 5))
        assertEquals(rows.size, rows.map { it.key }.toSet().size)
        val headers = rows.filter { it.item == null }.map { it.group }
        assertEquals(headers.sorted(), headers)
        assertEquals(headers.toSet().size, headers.size)
        assertEquals(11, rows.count { it.item != null })
    }
    @Test fun emptyGivesNoRows() = assertEquals(0, SettingsLayout.rows(emptyList()).size)
}
