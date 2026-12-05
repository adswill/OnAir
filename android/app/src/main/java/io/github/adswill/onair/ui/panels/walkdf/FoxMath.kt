// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

package io.github.adswill.onair.ui.panels.walkdf

import java.util.Locale

/* Fox hunt: the pure parts (no Android classes, JVM unit tested). The trail, heat colours, bearing sweep and CSV are in WalkMath.kt. */

/** A spot the user marked as the strongest. */
data class FoxMark(val tMs: Long, val lat: Double, val lon: Double, val levelDb: Double)

/** The beep for a level between [loDb] (quiet) and [hiDb] (loud): pitch rises 300..1800 Hz, the beeps come faster (same law as the walk panel). */
data class FoxTone(val pitchHz: Double, val beepsPerSec: Double)

fun foxTone(levelDb: Double, loDb: Double, hiDb: Double): FoxTone {
    val f = if (hiDb - loDb < 1e-6) 0.0 else ((levelDb - loDb) / (hiDb - loDb)).coerceIn(0.0, 1.0)
    return FoxTone(300.0 + 1500.0 * f, geigerRateHz(levelDb, loDb, hiDb))
}

/** The strongest second of the trail (null for an empty trail). */
fun strongest(samples: List<Sample>): Sample? = samples.maxByOrNull { it.levelDb }

enum class Saturation { OK, NEAR, CLIPPING }

/** The input is clipping (any clipped samples, or the ADC at full scale) or close to it: the user should add attenuation or lower the gain. */
fun saturation(clipFraction: Double, adcDbfs: Double): Saturation = when {
    clipFraction > 0.001 || adcDbfs > -1.0 -> Saturation.CLIPPING
    adcDbfs > -6.0 -> Saturation.NEAR
    else -> Saturation.OK
}

/** GPX 1.1 of the trail (level per point) with each mark as a waypoint named "Strongest". */
fun toFoxGpx(samples: List<Sample>, marks: List<FoxMark>, name: String = "OnAir SDR fox hunt"): String {
    val gpx = toGpx(samples, null, name)
    val w = StringBuilder()
    for (m in marks) w.append(String.format(Locale.US, "  <wpt lat=\"%.7f\" lon=\"%.7f\"><name>Strongest</name><desc>%.1f dB</desc></wpt>\n", m.lat, m.lon, m.levelDb))
    return gpx.replaceFirst("  <trk>", w.toString() + "  <trk>")
}
