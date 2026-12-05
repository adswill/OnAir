// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

package io.github.adswill.onair.ui

import io.github.adswill.onair.HighContrastDark
import io.github.adswill.onair.HighContrastLight
import io.github.adswill.onair.Palette
import io.github.adswill.onair.contrastRatio
import java.io.File
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class AccessibilityTest {
    @Test fun throttleAllowsOneAnnouncementPerGap() {
        val t = AnnounceThrottle(4000)
        assertTrue(t.allow(1000))
        assertFalse(t.allow(2000))
        assertFalse(t.allow(4999))
        assertTrue(t.allow(5000))
        assertFalse(t.allow(5001))
    }

    @Test fun throttleFirstCallAtTimeZeroIsAllowed() {
        assertTrue(AnnounceThrottle(4000).allow(0))
    }

    @Test fun accessibilityOptionsAreOffByDefault() {
        val u = UiPrefs()
        assertFalse(u.speakDecodes); assertFalse(u.highContrast); assertFalse(u.reduceMotion)
    }

    private fun check(p: Palette) {
        assertTrue(contrastRatio(p.text, p.window) >= 7.0)
        assertTrue(contrastRatio(p.muted, p.window) >= 7.0)
        assertTrue(contrastRatio(p.accent, p.window) >= 7.0)
        assertTrue(contrastRatio(p.border, p.window) >= 7.0)
        for (c in listOf(p.ok, p.warn, p.bad)) assertTrue(contrastRatio(c, p.window) >= 4.5)
    }
    @Test fun highContrastDarkMeetsAaa() = check(HighContrastDark)
    @Test fun highContrastLightMeetsAaa() = check(HighContrastLight)

    @Test fun contrastRatioKnownValues() {
        assertEquals(21.0, contrastRatio(androidx.compose.ui.graphics.Color.Black, androidx.compose.ui.graphics.Color.White), 0.01)
        assertEquals(1.0, contrastRatio(androidx.compose.ui.graphics.Color.White, androidx.compose.ui.graphics.Color.White), 0.001)
    }

    /** Every tappable thing declares a role (TalkBack says "button") and icons are never clickable without a label. */
    @Test fun everyClickableDeclaresARole() {
        val root = listOf(File("src/main/java"), File("app/src/main/java")).first { it.isDirectory }
        val allowed = setOf("TvFullscreen.kt") // the hidden five-tap exit gesture on the video, not a control
        val bad = root.walkTopDown().filter { it.extension == "kt" && it.name !in allowed }.flatMap { f ->
            f.readLines().withIndex().filter { (_, l) ->
                val i = l.indexOf(".clickable"); i >= 0 && !l.trimStart().startsWith("import") && !l.substring(i).contains("role =")
            }.map { (n, _) -> "${f.name}:${n + 1}" }
        }.toList()
        assertTrue("clickable without a role: $bad", bad.isEmpty())
    }

    @Test fun iconCallsAlwaysNameTheirDescription() {
        val root = listOf(File("src/main/java"), File("app/src/main/java")).first { it.isDirectory }
        val bad = root.walkTopDown().filter { it.extension == "kt" }.flatMap { f ->
            f.readLines().withIndex().filter { (_, l) -> Regex("""\bIcon\(""").containsMatchIn(l) && !l.contains("contentDescription") && !l.trimStart().let { it.startsWith("//") || it.startsWith("*") || it.startsWith("/*") } }
                .map { (n, _) -> "${f.name}:${n + 1}" }
        }.toList()
        assertTrue("Icon( without contentDescription on its line: $bad", bad.isEmpty())
    }
}
