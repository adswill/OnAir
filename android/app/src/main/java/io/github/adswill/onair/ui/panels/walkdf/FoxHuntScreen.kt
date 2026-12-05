// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

package io.github.adswill.onair.ui.panels.walkdf

import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.contentDescription
import android.media.AudioAttributes
import android.media.AudioFormat
import android.media.AudioTrack
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateListOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.drawscope.DrawScope
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import io.github.adswill.onair.CheckRow
import io.github.adswill.onair.Label
import io.github.adswill.onair.LocalPalette
import io.github.adswill.onair.Palette
import io.github.adswill.onair.PanelButton
import io.github.adswill.onair.PositionMap
import io.github.adswill.onair.R
import io.github.adswill.onair.ui.AppPermission
import io.github.adswill.onair.ui.ReceiverViewModel
import io.github.adswill.onair.ui.rememberPermissionRequest
import kotlin.math.PI
import kotlin.math.max
import kotlin.math.min
import kotlin.math.roundToInt
import kotlin.math.sin
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.withContext

/** The marks of the hunt (memory only, like the trail in [WalkSession]). */
private val foxMarks = mutableStateListOf<FoxMark>()

/**
 * Fox hunt: the tuned channel's level big and live, a beep that rises in pitch and rate with it, the trail on a map coloured by
 * strength, "mark strongest", a bearing from turning in place, an overload hint and CSV/GPX export. The trail, GPS and compass are the
 * ones of the walk-around DF panel ([WalkSession], [startSensors]). GPS and compass run only while this screen is open and started.
 * Untested on a phone (see docs/PATHWAY.md).
 */
@Composable
fun FoxHuntScreen(vm: ReceiverViewModel, modifier: Modifier = Modifier) {
    val p = LocalPalette.current
    val ctx = LocalContext.current
    val s = WalkSession
    @Suppress("UNUSED_VARIABLE") val ver = s.version
    val t by vm.telemetry.collectAsStateWithLifecycle()
    val meters by vm.meters.collectAsStateWithLifecycle()
    val settings by vm.settings.collectAsStateWithLifecycle()
    val level = t?.snrDb ?: t?.general?.levelDb
    val levelNow by rememberUpdatedState(level)
    var msg by remember { mutableStateOf<String?>(null) }
    var denied by remember { mutableStateOf(false) }
    var beep by remember { mutableStateOf(true) }
    val askPerm = rememberPermissionRequest(ctx)

    DisposableEffect(s.running) {
        if (!s.running) return@DisposableEffect onDispose { }
        val stop = startSensors(ctx) { msg = it }
        onDispose { stop() }
    }
    LaunchedEffect(s.running) {
        while (s.running) { levelNow?.let { s.addReading(System.currentTimeMillis(), it) }; delay(500) }
    }

    val span = levelSpan(s.samples.map { it.levelDb })
    val here = s.samples.lastOrNull()
    val shown = level ?: here?.levelDb
    val tone = if (shown != null) foxTone(shown, span.first, span.second) else FoxTone(300.0, 0.5)
    val toneNow by rememberUpdatedState(tone)
    LaunchedEffect(s.running, beep) {
        if (!s.running || !beep) return@LaunchedEffect
        val beeper = FoxBeeper()
        try {
            while (true) {
                val tn = toneNow
                withContext(Dispatchers.Default) { beeper.play(tn.pitchHz) }
                delay(max(40L, (1000.0 / tn.beepsPerSec).toLong() - 60L))
            }
        } finally { beeper.release() }
    }

    var pending by remember { mutableStateOf("") }
    val csv = rememberLauncherForActivityResult(ActivityResultContracts.CreateDocument("text/csv")) { u -> writeTo(ctx, u, pending) { msg = it } }
    val gpx = rememberLauncherForActivityResult(ActivityResultContracts.CreateDocument("application/gpx+xml")) { u -> writeTo(ctx, u, pending) { msg = it } }

    val sat = saturation(meters.clip.toDouble(), meters.adcDb.toDouble().let { if (it.isNaN()) -120.0 else it })
    Column(modifier.fillMaxSize().background(p.window).verticalScroll(rememberScrollState()).padding(12.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
        if (!s.running && s.samples.isEmpty()) Label(stringResource(R.string.fox_why), color = p.text, size = 13)
        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            PanelButton(stringResource(if (s.running) R.string.fox_pause else if (s.samples.isEmpty()) R.string.fox_start else R.string.fox_resume),
                on = s.running, modifier = Modifier.weight(1f)) {
                if (s.running) s.running = false
                else askPerm(listOf(AppPermission.LOCATION)) { r -> val ok = r[AppPermission.LOCATION] != false; denied = !ok; s.running = ok }
            }
            PanelButton(stringResource(R.string.fox_clear), modifier = Modifier.weight(1f), enabled = s.samples.isNotEmpty() || foxMarks.isNotEmpty()) {
                s.clear(); foxMarks.clear(); msg = null
            }
        }
        if (denied) Label(stringResource(R.string.fox_denied), color = p.bad)
        if (shown == null) Label(stringResource(R.string.fox_no_signal), color = p.warn)
        msg?.let { Label(it, color = p.warn) }

        Text(if (shown != null) "%.1f".format(shown) else "--", color = if (sat == Saturation.CLIPPING) p.bad else p.text, fontSize = 72.sp, fontWeight = FontWeight.Bold)
        Label(stringResource(R.string.fox_strength), color = p.muted)
        when (sat) {
            Saturation.CLIPPING -> Label(stringResource(R.string.fox_sat_clip), color = p.bad, size = 13)
            Saturation.NEAR -> Label(stringResource(R.string.fox_sat_near), color = p.warn, size = 13)
            Saturation.OK -> {}
        }
        Label(stringResource(R.string.fox_gps, if (s.lastAcc < 900) "%.0f m".format(s.lastAcc) else "--", s.heading?.let { "%.0f".format(it) } ?: "--"), color = p.muted)
        CheckRow(stringResource(R.string.fox_beep), beep) { beep = it }

        val mod = Modifier.fillMaxWidth().height(300.dp)
        val consent = settings.mapConsent
        val snap = s.samples; val marks = foxMarks.toList(); val la = s.lastLat; val lo = s.lastLon; val pal = p
        if (consent == 1 && here != null) {
            PositionMap(emptyList(), null, { }, consent, vm::setMapConsent, mod,
                overlay = { toScreen -> drawTrail(pal, snap, marks, la, lo, toScreen) }, homeOverride = here.lat to here.lon, startZoom = 17f)
        } else {
            val foxDesc = androidx.compose.ui.res.stringResource(R.string.a11y_fox_map, snap.size)
            Canvas(mod.background(p.plate).semantics { contentDescription = foxDesc }) {
                if (snap.isEmpty()) return@Canvas
                val lat0 = snap.sumOf { it.lat } / snap.size; val lon0 = snap.sumOf { it.lon } / snap.size
                val q = snap.map { toLocal(it.lat, it.lon, lat0, lon0) }
                val x0 = q.minOf { it.x }; val x1 = q.maxOf { it.x }; val y0 = q.minOf { it.y }; val y1 = q.maxOf { it.y }
                val sc = min(size.width / (max(40.0, x1 - x0) * 1.15), size.height / (max(40.0, y1 - y0) * 1.15)).toFloat()
                val cx = (x0 + x1) / 2; val cy = (y0 + y1) / 2
                drawTrail(pal, snap, marks, la, lo) { a, b ->
                    val d = toLocal(a, b, lat0, lon0)
                    Offset(size.width / 2 + ((d.x - cx) * sc).toFloat(), size.height / 2 - ((d.y - cy) * sc).toFloat())
                }
            }
        }

        PanelButton(stringResource(R.string.fox_mark), modifier = Modifier.fillMaxWidth(), enabled = s.samples.isNotEmpty()) {
            strongest(s.samples)?.let { foxMarks.add(FoxMark(it.tMs, it.lat, it.lon, it.levelDb)); msg = ctx.getString(R.string.fox_marked) }
        }

        Label(stringResource(R.string.fox_turn), color = p.text, size = 14)
        Label(stringResource(R.string.fox_turn_help), color = p.muted)
        PanelButton(if (s.sweeping) stringResource(R.string.fox_turn_end, s.sweepCount) else stringResource(R.string.fox_turn_start),
            on = s.sweeping, modifier = Modifier.fillMaxWidth(), enabled = s.running) {
            if (!s.sweeping) s.startSweep()
            else msg = s.endSweep()?.let { ctx.getString(R.string.fox_bearing, it.bearingDeg.roundToInt(), it.beamWidthDeg.roundToInt()) } ?: ctx.getString(R.string.fox_bearing_fail)
        }

        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            val have = s.samples.isNotEmpty()
            PanelButton(stringResource(R.string.fox_save_csv), modifier = Modifier.weight(1f), enabled = have) { pending = toCsv(s.samples); csv.launch("onair-foxhunt.csv") }
            PanelButton(stringResource(R.string.fox_save_gpx), modifier = Modifier.weight(1f), enabled = have) { pending = toFoxGpx(s.samples, foxMarks.toList()); gpx.launch("onair-foxhunt.gpx") }
        }
        Label(stringResource(R.string.fox_privacy), color = p.muted)
    }
}

/** Trail dots coloured cold to hot by strength, marks as rings, current position as a ring. */
private fun DrawScope.drawTrail(p: Palette, samples: List<Sample>, marks: List<FoxMark>, curLat: Double, curLon: Double, toScreen: (Double, Double) -> Offset) {
    if (samples.isEmpty()) return
    val (lo, hi) = levelSpan(samples.map { it.levelDb })
    for (i in 1 until samples.size) drawLine(p.grid, toScreen(samples[i - 1].lat, samples[i - 1].lon), toScreen(samples[i].lat, samples[i].lon), 2f)
    for (s in samples) drawCircle(Color(heatArgb(if (hi > lo) (s.levelDb - lo) / (hi - lo) else 0.5)), 8f, toScreen(s.lat, s.lon))
    for (m in marks) drawCircle(p.accent, 16f, toScreen(m.lat, m.lon), style = Stroke(4f))
    if (!curLat.isNaN()) drawCircle(p.bright, 11f, toScreen(curLat, curLon), style = Stroke(3f))
}

/** Plays short sine beeps of a given pitch on the media stream (quiet; the user's volume applies). */
private class FoxBeeper {
    private val rate = 16000
    private val track: AudioTrack? = try {
        AudioTrack.Builder()
            .setAudioAttributes(AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_MEDIA).setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION).build())
            .setAudioFormat(AudioFormat.Builder().setEncoding(AudioFormat.ENCODING_PCM_16BIT).setSampleRate(rate).setChannelMask(AudioFormat.CHANNEL_OUT_MONO).build())
            .setBufferSizeInBytes(rate / 5 * 2).setTransferMode(AudioTrack.MODE_STREAM).build().also { it.play() }
    } catch (_: Exception) { null }

    fun play(hz: Double) {
        val n = rate * 50 / 1000
        val buf = ShortArray(n) { i ->
            val env = min(1.0, min(i, n - 1 - i) / 80.0)                 // short fade in/out: no clicks
            (sin(2 * PI * hz * i / rate) * env * 9000).toInt().toShort()
        }
        track?.write(buf, 0, n)
    }

    fun release() { try { track?.stop(); track?.release() } catch (_: Exception) {} }
}
