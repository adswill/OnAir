// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

package io.github.adswill.onair.auto

import io.github.adswill.onair.model.FmInfo
import java.util.Locale

/** One row of the car's list: a folder ([browsable]) or a radio to play. */
data class AutoItem(val id: String, val title: String, val subtitle: String, val browsable: Boolean)

/** What the car shows while a radio plays: station on top, the text line below, the frequency as the small line. */
data class AutoNow(val title: String, val artist: String, val subtitle: String)

/** Android Auto browse tree and now-playing text as pure functions (unit tested); AutoMediaService only wires them to Android. */
object AutoLogic {
    const val ROOT = "onair:root"
    const val FAVOURITES = "onair:favourites"
    const val RADIO = "onair:radio"
    private const val MODE_PREFIX = "onair:mode:"

    /** The radio modes the car lists, by Modes index: DAB / DAB+, FM, DRM, HD Radio, AM broadcast. */
    val RADIO_MODES: List<Int> = listOf(10, 9, 12, 113, 11)
    /** Modes whose telemetry carries RDS (FM). */
    const val FM_MODE = 10
    /** Mode whose bridge call gives slide show pictures (DRM). */
    const val DRM_MODE = 11

    fun modeId(modeIndex: Int) = MODE_PREFIX + modeIndex
    fun modeOf(mediaId: String): Int? = if (mediaId.startsWith(MODE_PREFIX)) mediaId.removePrefix(MODE_PREFIX).toIntOrNull()?.takeIf { it in RADIO_MODES } else null

    /** Favourite radio modes, in the car's order. */
    fun favouriteModes(favourites: Set<Int>): List<Int> = RADIO_MODES.filter { it in favourites }

    /**
     * The children of [parent]: the root has Favourites (only when there are some) and All radio; both folders list radios.
     * [name] gives a mode's name, [freqMhz] the frequency last used with it (0 = none known), [favouritesName] / [radioName] the folder names.
     */
    fun children(
        parent: String, favourites: Set<Int>, name: (Int) -> String, freqMhz: (Int) -> Double, favouritesName: String, radioName: String,
    ): List<AutoItem>? = when (parent) {
        ROOT -> buildList {
            if (favouriteModes(favourites).isNotEmpty()) add(AutoItem(FAVOURITES, favouritesName, "", true))
            add(AutoItem(RADIO, radioName, "", true))
        }
        FAVOURITES -> favouriteModes(favourites).map { item(it, name, freqMhz) }
        RADIO -> RADIO_MODES.map { item(it, name, freqMhz) }
        else -> null
    }

    private fun item(mode: Int, name: (Int) -> String, freqMhz: (Int) -> Double) =
        AutoItem(modeId(mode), name(mode), frequency(freqMhz(mode)), false)

    /** "98.5 MHz", "693 kHz" (below 1.7 MHz: medium wave), "" when unknown. */
    fun frequency(mhz: Double): String = when {
        mhz <= 0.0 -> ""
        mhz < 1.7 -> String.format(Locale.US, "%d kHz", Math.round(mhz * 1000.0))
        mhz < 300.0 && mhz >= 87.0 && mhz <= 108.0 -> String.format(Locale.US, "%.1f MHz", mhz)
        else -> String.format(Locale.US, "%.3f MHz", mhz)
    }

    /** The mode the next / previous key lands on: the favourites when there are some, else all the radios; wraps around. */
    fun neighbour(current: Int, favourites: Set<Int>, step: Int): Int {
        val list = favouriteModes(favourites).ifEmpty { RADIO_MODES }
        val i = list.indexOf(current)
        if (i < 0) return list[if (step < 0) list.size - 1 else 0]
        return list[Math.floorMod(i + step, list.size)]
    }

    /** What the play key starts when the receiver is idle: the current mode when it is a radio, else the first favourite, else the first radio. */
    fun playTarget(current: Int, favourites: Set<Int>): Int =
        if (current in RADIO_MODES) current else favouriteModes(favourites).firstOrNull() ?: RADIO_MODES.first()

    /** Station name, the text it sends and the frequency. [fm] is the RDS data of the FM mode; [summary] the receiver's own one-line summary. */
    fun nowPlaying(modeName: String, freqMhz: Double, fm: FmInfo?, summary: String): AutoNow {
        val f = frequency(freqMhz)
        val ps = fm?.ps?.trim().orEmpty()
        val rt = fm?.rt?.trim().orEmpty()
        val title = ps.ifEmpty { modeName }
        val text = when {
            rt.isNotEmpty() -> rt
            fm != null && fm.pty.isNotBlank() -> fm.pty.trim()
            else -> summary.lineSequence().firstOrNull().orEmpty().trim().take(120)
        }
        return AutoNow(title, text, if (ps.isEmpty()) f else listOf(modeName, f).filter { it.isNotEmpty() }.joinToString(" · "))
    }

    /** Who may browse and control the radio from outside: the app itself, the system, and Google's car apps. */
    private val TRUSTED = setOf("com.google.android.projection.gearhead", "com.google.android.autosimulator", "com.google.android.carassistant", "com.android.systemui", "com.android.car", "com.google.android.googlequicksearchbox")
    const val SYSTEM_UID = 1000
    fun callerAllowed(pkg: String?, uid: Int, ownPackage: String): Boolean = uid == SYSTEM_UID || pkg == ownPackage || pkg in TRUSTED
}
