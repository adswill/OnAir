// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

package io.github.adswill.onair.ui

import android.os.SystemClock
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalView
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.LiveRegionMode
import androidx.compose.ui.semantics.liveRegion
import androidx.compose.ui.semantics.semantics
import io.github.adswill.onair.R

/** Throttle for spoken decode announcements: at most one per [minGapMs], so a busy channel never floods the screen reader. */
class AnnounceThrottle(private val minGapMs: Long = 4000L) {
    private var last = Long.MIN_VALUE
    /** True (and the clock restarts) when an announcement may be spoken at [nowMs]. */
    fun allow(nowMs: Long): Boolean {
        if (last != Long.MIN_VALUE && nowMs - last < minGapMs) return false
        last = nowMs; return true
    }
}

/** Marks a status text so TalkBack reads changes politely (waits for the current speech, never interrupts). */
fun Modifier.politeLiveRegion(): Modifier = semantics { liveRegion = LiveRegionMode.Polite }

/**
 * Speaks [latest] (the newest decode or message) through TalkBack when [enabled] and [count] grew, throttled.
 * Does nothing when no screen reader is running (announceForAccessibility is silent then).
 */
@Composable
fun AnnounceNewDecodes(enabled: Boolean, count: Int, latest: String) {
    val view = LocalView.current
    val throttle = remember { AnnounceThrottle() }
    val text by rememberUpdatedState(latest)
    val prefix = stringResource(R.string.a11y_new_decode, "")
    val seen = remember { intArrayOf(count) }
    LaunchedEffect(count, enabled) {
        if (enabled && count > seen[0] && text.isNotBlank() && throttle.allow(SystemClock.elapsedRealtime())) {
            view.announceForAccessibility(prefix + text)
        }
        seen[0] = count
    }
}
