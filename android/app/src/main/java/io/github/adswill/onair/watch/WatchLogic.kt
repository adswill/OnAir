// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

package io.github.adswill.onair.watch

import io.github.adswill.onair.model.ResultTable
import kotlin.math.abs

/** What a watch-list entry is. The order is the bit number in Settings.watchKinds. */
enum class WatchKind(val code: String) {
    AIRCRAFT("air"), SHIP("ship"), HAM("ham"), PAGER("pager"), FREQUENCY("freq");

    val bit: Int get() = 1 shl ordinal

    companion object {
        const val ALL = 31
        fun of(code: String): WatchKind? = entries.firstOrNull { it.code == code }
    }
}

/** One watch-list entry: an ICAO or callsign, a MMSI or ship name, a call sign, a pager keyword or capcode, or a frequency in MHz. */
data class WatchTerm(val kind: WatchKind, val text: String) {
    val key: String get() = kind.code + "|" + text.trim().lowercase()

    companion object {
        /** The stored form: one "kind|text" per line. Lines that are not understood are dropped. */
        fun parse(stored: String): List<WatchTerm> = stored.lineSequence().mapNotNull { line ->
            val i = line.indexOf('|')
            if (i <= 0) return@mapNotNull null
            val k = WatchKind.of(line.substring(0, i)) ?: return@mapNotNull null
            val t = line.substring(i + 1).trim()
            if (t.isEmpty()) null else WatchTerm(k, t)
        }.toList()

        fun encode(terms: List<WatchTerm>): String = terms.joinToString("\n") { it.kind.code + "|" + it.text.trim().replace('\n', ' ') }
    }
}

/** A watch-list entry that showed up in the receiver's tables: [row] is the table row (with [cols] naming its cells). */
data class WatchHit(val term: WatchTerm, val cols: List<String>, val row: List<String>) {
    /** The cell of the column whose name contains [part] (case-insensitive), "" if none. */
    fun cell(part: String): String {
        val i = cols.indexOfFirst { it.contains(part, ignoreCase = true) }
        return if (i in row.indices) row[i].trim() else ""
    }
}

object WatchMatcher {
    /** MHz tolerance for a watched frequency (5 kHz: the cell rounds, the radio drifts). */
    const val FREQ_TOLERANCE_MHZ = 0.005

    /** Every term of an enabled kind found in [tables]. A term is reported once per call (its first row). */
    fun find(tables: List<ResultTable>, terms: List<WatchTerm>, kinds: Int = WatchKind.ALL): List<WatchHit> {
        if (terms.isEmpty() || tables.isEmpty()) return emptyList()
        val out = ArrayList<WatchHit>()
        for (term in terms) {
            if (kinds and term.kind.bit == 0) continue
            val hit = tables.firstNotNullOfOrNull { t -> t.rows.firstOrNull { r -> rowMatches(term, t.cols, r) }?.let { WatchHit(term, t.cols, it) } }
            if (hit != null) out.add(hit)
        }
        return out
    }

    fun rowMatches(term: WatchTerm, cols: List<String>, row: List<String>): Boolean {
        val want = term.text.trim()
        if (want.isEmpty()) return false
        return when (term.kind) {
            WatchKind.PAGER -> row.any { it.contains(want, ignoreCase = true) }                // a keyword inside a message, or a capcode
            WatchKind.FREQUENCY -> {
                val w = want.removeSuffix("MHz").removeSuffix("mhz").trim().toDoubleOrNull() ?: return false
                row.indices.any { i -> cols.getOrNull(i)?.contains("freq", ignoreCase = true) == true && leadingNumber(row[i])?.let { abs(it - w) <= FREQ_TOLERANCE_MHZ } == true }
            }
            else -> row.any { it.trim().equals(want, ignoreCase = true) }                         // an id or name: the whole cell
        }
    }

    private fun leadingNumber(s: String): Double? = Regex("^\\s*(\\d+(?:[.,]\\d+)?)").find(s)?.groupValues?.get(1)?.replace(',', '.')?.toDoubleOrNull()
}

/** Quiet hours: minutes of the day, may wrap over midnight (22:00 to 07:00). Equal start and end means no quiet time. */
object QuietHours {
    fun isQuiet(startMin: Int, endMin: Int, nowMin: Int): Boolean = when {
        startMin == endMin -> false
        startMin < endMin -> nowMin in startMin until endMin
        else -> nowMin >= startMin || nowMin < endMin
    }
}

/**
 * Keeps the watch from being flooded: one alert per item per [itemGapMs]; and when [burstMax] alerts went out within [burstWindowMs]
 * the next ones are not sent one by one but counted for a digest. Not thread-safe: call from one coroutine.
 */
class AlertRateLimiter(
    private val itemGapMs: Long = 10 * 60_000L,
    private val burstMax: Int = 3,
    private val burstWindowMs: Long = 5 * 60_000L,
) {
    enum class Decision { SEND, SUPPRESS, DIGEST }

    private val lastSeen = HashMap<String, Long>()
    private val sent = ArrayDeque<Long>()

    fun offer(key: String, now: Long): Decision {
        val last = lastSeen[key]
        if (last != null && now - last < itemGapMs) return Decision.SUPPRESS
        lastSeen[key] = now
        while (sent.isNotEmpty() && now - sent.first() >= burstWindowMs) sent.removeFirst()
        if (sent.size >= burstMax) return Decision.DIGEST
        sent.addLast(now)
        return Decision.SEND
    }

    /** Forgets what happened (the user turned alerts off and on again). */
    fun reset() { lastSeen.clear(); sent.clear() }
}

/** The words of a watch notification; the labels come from the app's strings so this stays plain and testable. */
object WatchText {
    const val TITLE_MAX = 40

    /** "ICAO 4CA1B2 overhead 12 km": what (the kind label and the entry) and where. Cut to [TITLE_MAX] for a small screen. */
    fun title(kindLabel: String, term: String, where: String): String {
        val s = listOf(kindLabel, term.trim(), where.trim()).filter { it.isNotEmpty() }.joinToString(" ")
        return if (s.length <= TITLE_MAX) s else s.substring(0, TITLE_MAX - 1).trimEnd() + "…"
    }

    /** The row as "Column: value" lines, empty cells left out, at most [maxLines]. */
    fun body(modeName: String, freqMhz: Double, hit: WatchHit, maxLines: Int = 6): String {
        val lines = hit.cols.indices.filter { it in hit.row.indices && hit.row[it].isNotBlank() }.take(maxLines).map { hit.cols[it] + ": " + hit.row[it].trim() }
        val head = String.format(java.util.Locale.US, "%s  ·  %.4f MHz", modeName, freqMhz)
        return (listOf(head) + lines).joinToString("\n")
    }

    /** "overhead 12 km" style: the distance cell when the table has one, else the mode name. */
    fun where(hit: WatchHit, modeName: String, overhead: String): String {
        val d = listOf("dist", "range").firstNotNullOfOrNull { c -> hit.cell(c).takeIf { it.isNotEmpty() } }
        return if (d != null) "$overhead $d" else modeName
    }
}
