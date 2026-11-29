// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

package io.github.adswill.onair.ui.settings

import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalInspectionMode
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import io.github.adswill.onair.AppGraph
import io.github.adswill.onair.Dropdown
import io.github.adswill.onair.LocalPalette
import io.github.adswill.onair.LocalTextFamily
import io.github.adswill.onair.PanelButton
import io.github.adswill.onair.R
import io.github.adswill.onair.SwitchRow
import io.github.adswill.onair.TextBox
import io.github.adswill.onair.TypeScale
import io.github.adswill.onair.settings.Settings
import io.github.adswill.onair.watch.WatchKind
import io.github.adswill.onair.watch.WatchTerm
import kotlinx.coroutines.launch

/** Settings > Watch alerts (4.8): the switch, what to watch, which kinds send alerts, quiet hours. Off by default. */
@Composable
fun WatchSettings(s: Settings) {
    if (LocalInspectionMode.current) return
    val scope = rememberCoroutineScope()
    val p = LocalPalette.current
    fun save(f: (Settings) -> Settings) { scope.launch { AppGraph.settings.update(f) } }
    val kinds = listOf(
        WatchKind.AIRCRAFT to R.string.watch_kind_aircraft, WatchKind.SHIP to R.string.watch_kind_ship, WatchKind.HAM to R.string.watch_kind_ham,
        WatchKind.PAGER to R.string.watch_kind_pager, WatchKind.FREQUENCY to R.string.watch_kind_freq,
    )
    val terms = WatchTerm.parse(s.watchTerms)
    var kindIdx by remember { mutableIntStateOf(0) }
    var text by remember { mutableStateOf("") }
    val hours = (0..23).map { "%02d:00".format(it) }
    Column {
        SwitchRow(stringResource(R.string.watch_send), s.watchOn, { on -> save { x -> x.copy(watchOn = on) } }, help = stringResource(R.string.watch_send_help))
        if (s.watchOn) {
            for ((k, label) in kinds) SwitchRow(stringResource(label), s.watchKinds and k.bit != 0, { on -> save { x -> x.copy(watchKinds = if (on) x.watchKinds or k.bit else x.watchKinds and k.bit.inv()) } })
            Dropdown(kinds.map { stringResource(it.second) }, kindIdx, { kindIdx = it }, label = stringResource(R.string.watch_add_kind))
            Row(verticalAlignment = Alignment.CenterVertically) {
                TextBox(text, { text = it }, Modifier.weight(1f), label = stringResource(R.string.watch_add_text))
                PanelButton(stringResource(R.string.watch_add), modifier = Modifier.padding(start = 6.dp), enabled = text.isNotBlank()) {
                    val t = WatchTerm(kinds[kindIdx].first, text.trim())
                    save { x -> x.copy(watchTerms = WatchTerm.encode((WatchTerm.parse(x.watchTerms).filter { it.key != t.key }) + t)) }
                    text = ""
                }
            }
            for (t in terms) Row(Modifier.fillMaxWidth().padding(vertical = 2.dp), verticalAlignment = Alignment.CenterVertically) {
                Text(stringResource(kinds.first { it.first == t.kind }.second) + ": " + t.text, Modifier.weight(1f), color = p.text, fontFamily = LocalTextFamily.current, fontSize = TypeScale.BODY_LARGE.sp)
                PanelButton(stringResource(R.string.watch_remove)) { save { x -> x.copy(watchTerms = WatchTerm.encode(WatchTerm.parse(x.watchTerms).filter { it.key != t.key })) } }
            }
            SwitchRow(stringResource(R.string.watch_quiet), s.watchQuietOn, { on -> save { x -> x.copy(watchQuietOn = on) } }, help = stringResource(R.string.watch_quiet_help))
            if (s.watchQuietOn) {
                Dropdown(hours, (s.watchQuietStart / 60).coerceIn(0, 23), { h -> save { x -> x.copy(watchQuietStart = h * 60) } }, label = stringResource(R.string.watch_quiet_from))
                Dropdown(hours, (s.watchQuietEnd / 60).coerceIn(0, 23), { h -> save { x -> x.copy(watchQuietEnd = h * 60) } }, label = stringResource(R.string.watch_quiet_to))
            }
        }
    }
}
