// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

package io.github.adswill.onair.auto

import android.graphics.Bitmap
import android.os.Bundle
import android.support.v4.media.MediaBrowserCompat
import android.support.v4.media.MediaDescriptionCompat
import android.support.v4.media.MediaMetadataCompat
import android.support.v4.media.session.MediaSessionCompat
import android.support.v4.media.session.PlaybackStateCompat
import androidx.media.MediaBrowserServiceCompat
import io.github.adswill.onair.AppGraph
import io.github.adswill.onair.R
import io.github.adswill.onair.data.Phase
import io.github.adswill.onair.ui.UiGraph
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.flow.distinctUntilChanged
import kotlinx.coroutines.launch

/**
 * OnAir on the car's screen (Android Auto, Android Automotive media apps): a station list, what plays now, next / previous and play / pause
 * from the steering wheel. It only controls the receive session the app already has (ReceiverRepository, played by the native receiver and
 * kept alive by ReceiverService); the media session here carries the buttons and the text. Browse tree and text: [AutoLogic].
 * DRM slide show pictures become the cover art; DAB slide shows are not available on Android yet.
 */
class AutoMediaService : MediaBrowserServiceCompat() {
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main.immediate)
    private lateinit var session: MediaSessionCompat
    private var art: Bitmap? = null
    private var artJob: Job? = null
    private var lastSeq = -1L

    private val repo get() = AppGraph.repository
    private fun favourites() = UiGraph.prefs.prefs.value.favourites
    private fun modeName(i: Int) = resources.getStringArray(R.array.mode_names).getOrElse(i) { getString(R.string.app_name) }

    override fun onCreate() {
        super.onCreate()
        session = MediaSessionCompat(this, "OnAirAuto").apply {
            setCallback(object : MediaSessionCompat.Callback() {
                override fun onPlay() { play(AutoLogic.playTarget(repo.state.value.modeIndex, favourites())) }
                override fun onPlayFromMediaId(mediaId: String?, extras: Bundle?) { AutoLogic.modeOf(mediaId.orEmpty())?.let { play(it) } }
                override fun onPause() { repo.stop() }
                override fun onStop() { repo.stop() }
                override fun onSkipToNext() { play(AutoLogic.neighbour(repo.state.value.modeIndex, favourites(), +1)) }
                override fun onSkipToPrevious() { play(AutoLogic.neighbour(repo.state.value.modeIndex, favourites(), -1)) }
            })
            isActive = true
        }
        sessionToken = session.sessionToken
        scope.launch {
            combine(repo.state, repo.telemetry) { st, t -> Triple(st, t, art) }
                .distinctUntilChanged { a, b ->
                    a.first.phase == b.first.phase && a.first.modeIndex == b.first.modeIndex && a.first.freqMhz == b.first.freqMhz &&
                        a.first.error == b.first.error && a.second?.fm == b.second?.fm && a.second?.summary == b.second?.summary && a.third === b.third
                }
                .collect { (st, t, bmp) -> publish(st.phase, st.modeIndex, st.freqMhz, st.error, t?.fm, t?.summary.orEmpty(), bmp) }
        }
        // the DRM station's slide show: poll the bridge, like the Data panel does
        artJob = scope.launch {
            while (true) {
                if (repo.state.value.let { it.running && it.modeIndex == AutoLogic.DRM_MODE }) {
                    val s = try { repo.drmSlide(lastSeq) } catch (_: Exception) { null }
                    if (s != null) { lastSeq = s.seq; art = Bitmap.createBitmap(s.argb, s.w, s.h, Bitmap.Config.ARGB_8888) }
                } else if (art != null) { art = null; lastSeq = -1L }
                delay(3000)
            }
        }
    }

    /** Picks the radio and starts it (one tap, as in the mode picker). */
    private fun play(mode: Int) {
        val st = repo.state.value
        if (mode != st.modeIndex) repo.selectMode(mode)
        repo.startIfIdle()
    }

    private fun publish(phase: Phase, mode: Int, freq: Double, error: String, fm: io.github.adswill.onair.model.FmInfo?, summary: String, bmp: Bitmap?) {
        val now = AutoLogic.nowPlaying(modeName(mode), freq, fm, if (mode == AutoLogic.FM_MODE) "" else summary)
        session.setMetadata(
            MediaMetadataCompat.Builder()
                .putString(MediaMetadataCompat.METADATA_KEY_MEDIA_ID, AutoLogic.modeId(mode))
                .putString(MediaMetadataCompat.METADATA_KEY_TITLE, now.title)
                .putString(MediaMetadataCompat.METADATA_KEY_ARTIST, now.artist)
                .putString(MediaMetadataCompat.METADATA_KEY_DISPLAY_SUBTITLE, now.subtitle)
                .putBitmap(MediaMetadataCompat.METADATA_KEY_ALBUM_ART, bmp)
                .build(),
        )
        val state = when {
            phase == Phase.STARTING -> PlaybackStateCompat.STATE_BUFFERING
            phase == Phase.RUNNING || phase == Phase.STOPPING -> PlaybackStateCompat.STATE_PLAYING
            error.isNotEmpty() -> PlaybackStateCompat.STATE_ERROR
            else -> PlaybackStateCompat.STATE_PAUSED
        }
        val b = PlaybackStateCompat.Builder()
            .setActions(
                PlaybackStateCompat.ACTION_PLAY or PlaybackStateCompat.ACTION_PAUSE or PlaybackStateCompat.ACTION_STOP or PlaybackStateCompat.ACTION_PLAY_PAUSE or
                    PlaybackStateCompat.ACTION_SKIP_TO_NEXT or PlaybackStateCompat.ACTION_SKIP_TO_PREVIOUS or PlaybackStateCompat.ACTION_PLAY_FROM_MEDIA_ID,
            )
            .setState(state, PlaybackStateCompat.PLAYBACK_POSITION_UNKNOWN, 1f)
        if (state == PlaybackStateCompat.STATE_ERROR) b.setErrorMessage(PlaybackStateCompat.ERROR_CODE_APP_ERROR, error)
        session.setPlaybackState(b.build())
    }

    override fun onGetRoot(clientPackageName: String, clientUid: Int, rootHints: Bundle?): BrowserRoot? =
        if (AutoLogic.callerAllowed(clientPackageName, clientUid, packageName)) BrowserRoot(AutoLogic.ROOT, null) else null

    override fun onLoadChildren(parentId: String, result: Result<MutableList<MediaBrowserCompat.MediaItem>>) {
        val s = repo.settings.value
        val rows = AutoLogic.children(
            parentId, favourites(), ::modeName, { s.freqMhz[it] ?: 0.0 }, getString(R.string.favourites), getString(R.string.auto_all_radio),
        )
        if (rows == null) { result.sendResult(mutableListOf()); return }
        result.sendResult(
            rows.map {
                MediaBrowserCompat.MediaItem(
                    MediaDescriptionCompat.Builder().setMediaId(it.id).setTitle(it.title).setSubtitle(it.subtitle).build(),
                    if (it.browsable) MediaBrowserCompat.MediaItem.FLAG_BROWSABLE else MediaBrowserCompat.MediaItem.FLAG_PLAYABLE,
                )
            }.toMutableList(),
        )
    }

    override fun onDestroy() {
        artJob?.cancel()
        scope.cancel()
        session.isActive = false
        session.release()
        super.onDestroy()
    }
}
