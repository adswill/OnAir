// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

package io.github.adswill.onair.watch

import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import androidx.core.app.NotificationCompat
import androidx.core.app.NotificationManagerCompat
import io.github.adswill.onair.MainActivity
import io.github.adswill.onair.R
import io.github.adswill.onair.data.ReceiverRepository
import io.github.adswill.onair.diag.AppLog
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.launch
import java.util.Calendar

/**
 * Watch-list alerts for a smartwatch. Wear OS (and most watches) mirror the phone's notifications, so a hit becomes a short, high-importance
 * notification with a Wear extender: a title that says what and where, the row as the body, and "Open" and "Mute 1 h" buttons that work
 * from the watch. Off until the user turns it on; nothing leaves the phone. The matching is [WatchMatcher] on the tables the receiver
 * already makes for the screen.
 */
class WatchAlerts(private val ctx: Context, private val repo: ReceiverRepository) {
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Default)
    private val limiter = AlertRateLimiter()
    private var wasOn = false
    private var digestCount = 0

    fun start() {
        scope.launch {
            combine(repo.telemetry, repo.settings) { t, s -> t to s }.collect { (t, s) ->
                try {
                    if (!s.watchOn) { if (wasOn) { limiter.reset(); digestCount = 0 }; wasOn = false; return@collect }
                    wasOn = true
                    if (t == null || t.tables.isEmpty()) return@collect
                    val terms = WatchTerm.parse(s.watchTerms)
                    val hits = WatchMatcher.find(t.tables, terms, s.watchKinds)
                    if (hits.isEmpty()) return@collect
                    val now = System.currentTimeMillis()
                    if (isMuted(ctx, now)) return@collect
                    val cal = Calendar.getInstance()
                    if (s.watchQuietOn && QuietHours.isQuiet(s.watchQuietStart, s.watchQuietEnd, cal.get(Calendar.HOUR_OF_DAY) * 60 + cal.get(Calendar.MINUTE))) return@collect
                    val st = repo.state.value
                    val modeName = ctx.resources.getStringArray(R.array.mode_names).getOrElse(st.modeIndex) { ctx.getString(R.string.app_name) }
                    for (h in hits) when (limiter.offer(h.term.key, now)) {
                        AlertRateLimiter.Decision.SEND -> post(h, st.modeIndex, modeName, st.freqMhz)
                        AlertRateLimiter.Decision.DIGEST -> { digestCount++; postDigest() }
                        AlertRateLimiter.Decision.SUPPRESS -> {}
                    }
                } catch (e: Exception) {
                    AppLog.w("watch", "alert failed: ${e.message}")
                }
            }
        }
    }

    private fun kindLabel(k: WatchKind) = ctx.getString(when (k) {
        WatchKind.AIRCRAFT -> R.string.watch_kind_aircraft_short; WatchKind.SHIP -> R.string.watch_kind_ship_short
        WatchKind.HAM -> R.string.watch_kind_ham_short; WatchKind.PAGER -> R.string.watch_kind_pager_short; WatchKind.FREQUENCY -> R.string.watch_kind_freq_short
    })

    private fun canPost() = NotificationManagerCompat.from(ctx).areNotificationsEnabled()

    private fun openIntent() = PendingIntent.getActivity(ctx, 10, Intent(ctx, MainActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP), PendingIntent.FLAG_IMMUTABLE)

    private fun action(titleRes: Int, pi: PendingIntent) = NotificationCompat.Action.Builder(0, ctx.getString(titleRes), pi).build()

    private fun post(h: WatchHit, modeIndex: Int, modeName: String, freq: Double) {
        if (!canPost()) return
        ensureChannel(ctx)
        val title = WatchText.title(kindLabel(h.term.kind), h.term.text, WatchText.where(h, modeName, ctx.getString(R.string.watch_overhead)))
        val body = WatchText.body(modeName, freq, h)
        val mute = PendingIntent.getBroadcast(ctx, 11, Intent(ctx, WatchActionReceiver::class.java).setAction(ACTION_MUTE), PendingIntent.FLAG_IMMUTABLE)
        val open = action(R.string.watch_open, openIntent())
        val muteA = action(R.string.watch_mute_hour, mute)
        val n = NotificationCompat.Builder(ctx, CHANNEL_ID)
            .setSmallIcon(R.drawable.ic_notification)
            .setContentTitle(title)
            .setContentText(body.lineSequence().drop(1).firstOrNull() ?: body)
            .setStyle(NotificationCompat.BigTextStyle().bigText(body))
            .setContentIntent(openIntent())
            .setAutoCancel(true)
            .setCategory(NotificationCompat.CATEGORY_MESSAGE)
            .setPriority(NotificationCompat.PRIORITY_HIGH)
            .setVibrate(VIBRATION)
            .setGroup("watch_$modeIndex")
            .addAction(open)
            .addAction(muteA)
            .extend(NotificationCompat.WearableExtender().addAction(open).addAction(muteA))
            .build()
        try { NotificationManagerCompat.from(ctx).notify(NOTE_BASE + (h.term.key.hashCode() and 0xFFFF), n) } catch (e: SecurityException) { AppLog.w("watch", "no notification permission") }
    }

    private fun postDigest() {
        if (!canPost()) return
        ensureChannel(ctx)
        val n = NotificationCompat.Builder(ctx, CHANNEL_ID)
            .setSmallIcon(R.drawable.ic_notification)
            .setContentTitle(ctx.getString(R.string.watch_digest_title, digestCount))
            .setContentText(ctx.getString(R.string.watch_digest_text))
            .setContentIntent(openIntent())
            .setAutoCancel(true)
            .setOnlyAlertOnce(true)
            .setPriority(NotificationCompat.PRIORITY_DEFAULT)
            .build()
        try { NotificationManagerCompat.from(ctx).notify(DIGEST_ID, n) } catch (e: SecurityException) { AppLog.w("watch", "no notification permission") }
    }

    companion object {
        const val CHANNEL_ID = "watch_alerts"
        const val ACTION_MUTE = "io.github.adswill.onair.WATCH_MUTE"
        private const val NOTE_BASE = 1000
        private const val DIGEST_ID = 2
        private val VIBRATION = longArrayOf(0, 200, 120, 200)
        const val MUTE_MS = 60 * 60_000L
        private const val PREFS = "watch_alerts"

        fun isMuted(ctx: Context, now: Long = System.currentTimeMillis()): Boolean = ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getLong("mutedUntil", 0L) > now
        fun muteFor(ctx: Context, ms: Long = MUTE_MS) { ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putLong("mutedUntil", System.currentTimeMillis() + ms).apply() }

        fun ensureChannel(ctx: Context) {
            val nm = ctx.getSystemService(NotificationManager::class.java) ?: return
            if (nm.getNotificationChannel(CHANNEL_ID) != null) return
            nm.createNotificationChannel(
                NotificationChannel(CHANNEL_ID, ctx.getString(R.string.channel_watch), NotificationManager.IMPORTANCE_HIGH).apply {
                    description = ctx.getString(R.string.channel_watch_desc)
                    enableVibration(true)
                    vibrationPattern = VIBRATION
                },
            )
        }
    }
}

/** The "Mute 1 h" button of a watch alert (works from the watch too). */
class WatchActionReceiver : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) {
        if (intent.action == WatchAlerts.ACTION_MUTE) {
            WatchAlerts.muteFor(context)
            AppLog.i("watch", "alerts muted for an hour")
        }
    }
}
