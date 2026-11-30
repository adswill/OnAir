// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Choosing a receiver mode: selectMode(), the highlight and search tests on a kModes row, the search box of the
// mode drop-downs and the segmented mode selector of the top bar. The table itself is in mode_table.cpp.
// Search matches the name, the sub line, the blurb and the extra search words of a kModes row.
#include "../app.h"
#include "../state/presets_app.h"
#include "../state/tune_worker.h"
#include "kit/mode_panel.h"
#include "mode_switch.h"
#include "dect2/engine/rate_choice.h"
#include "dect2/source/antenna_ports.h"
#include "dect2/hdr/hdr_rx.h"
#include "dect2/source/hamlib_link.h"
#include "dect2/source/iq_file.h"
#include <algorithm>
#include <cctype>
#include <memory>
#include <thread>
#include "toolbar_internal.h"

float gSwitchWidth = 420;   // width of the mode selector as drawn (the guided tour points at it)

bool modeSwitchKeepsRadio(App& a, int oldFam, int oldDev) {
    if (!a.engine.running() || a.devIdx < 0 || a.devIdx >= (int)a.devices.size()) return false;
    const double curRate = a.engine.radioRate(), curBb = a.tune.basebandFilterHz;
    const DeviceInfo& d = a.devices[a.devIdx];
    modeswitch::Input in;
    in.running = true;
    in.liveRetune = d.isRadio() && d.kind != DeviceInfo::Hamlib;
    in.generalInvolved = isGeneralFamily(oldFam) || isGeneralFamily(a.family);
    in.sameRadio = a.devIdx == oldDev;
    a.tune.centerHz = a.freqMhz * 1e6;
    applyBandwidth(a);   // the new mode's rate and filter in a.tune
    in.curRateHz = curRate;
    in.newRateHz = deliveredRate(rateLimitsOf(d), a.tune.sampleRate);
    in.newMinRateHz = modeMinSampleRate(a);
    in.curBasebandHz = curBb; in.newBasebandHz = a.tune.basebandFilterHz;
    in.newCenterHz = a.tune.centerHz;
    in.radioMinHz = d.minFreqHz; in.radioMaxHz = d.maxFreqHz;
    return !modeswitch::restartNeeded(in);
}
void modeSwitchRetune(App& a) {
    tunework::discard(a.engine);
    a.tune.centerHz = a.freqMhz * 1e6;
    applyBandwidth(a);
    a.engine.setStandard(engineStd(a));
    a.engine.retune(a.tune);
    savePrefs(a);
    a.smooth.clear(); a.peak.clear(); a.lastSeq = 0;
}

void selectMode(App& a, int fam, const char* subId) {
    if (txViewFlag()) { txSelectMode(a, fam, subId); return; }
    if (int k = 0; autodetRow(subId, &k)) { autodetSelect(a, k); return; }   // "TV (auto)", "Digital voice (auto)"
    autodetCancel(a);   // any other row: the automatic mode ends
    modeRecordRecent(a, fam, subId);   // the Mode Browser's Recent tab
    const int sub = subIndexOf(subId);
    if (fam == a.family && (sub == a.sub || !sub)) return;
    // Switch in one action: stop the old decoder before updating the mode, then
    // restart using the new mode's own frequency, sample rate and bandwidth.
    const bool wasRunning = a.engine.running();
    if (wasRunning && a.engine.recordingStats().active) { a.engine.log("stop the recording before switching mode"); return; }   // stopping the radio would end it
    // #651: keep the frequency the radio is on (Shift-click, or "Keep frequency" in the Mode Browser): the decoder is chosen for the signal being heard
    const bool keepFreq = ImGui::GetIO().KeyShift || plat::prefs().getB("modeKeepFreq", false);   // Settings > General: Keep the frequency when changing mode (same pref)
    const double keepMhz = a.freqMhz;
    const bool wasSimple = modepanel::simple(a), hadSimple = modepanel::available(a);   // the view the user is in stays
    const int oldFam = a.family, oldDev = a.devIdx;
    const bool maybeLive = wasRunning && (isGeneralFamily(oldFam) || isGeneralFamily(fam));   // General <-> decoder: the radio may keep running
    if (wasRunning && !maybeLive) { tunework::discard(a.engine); a.engine.stop(); }
    setMode(a, fam, sub);
    if (hadSimple && modepanel::available(a)) modepanel::setSimple(a, wasSimple);   // simple stays simple, advanced stays advanced, unless the new mode has no simple view
    presetsapp::applyModeDefault(a);   // the mode's default preset, when the user set one
    firstBandPick(a);                 // E9: a shortwave mode's first opening goes to a band that is open now
    if (keepFreq && fam >= 6 && keepMhz > 0) a.freqMhz = keepMhz;   // before My station picks a radio: it judges the frequency kept
    stationAutoPick(a);                // My station: a better free radio when this one cannot do the mode
    const bool live = maybeLive && modeSwitchKeepsRadio(a, oldFam, oldDev);
    if (maybeLive && !live) { tunework::discard(a.engine); a.engine.stop(); }
    savePrefs(a);
    if (live) { a.engine.log("switching receiver mode (radio keeps running)"); modeSwitchRetune(a); }
    else if (wasRunning) {
        a.engine.log("switching receiver mode");
        startReceiver(a);
        // the skimmers (CW 34, PSK 36) read a whole window around the dial: with the frequency kept the signal on the dial is the one to
        // hear and show, not the strongest one next to it (#651: CW on 14010 played the signal at 14008)
        if (keepFreq && keepMhz > 0 && a.engine.running()) {
            if (fam == 34) a.engine.cw().setFocusHz(0);
            else if (fam == 36) a.engine.psk().setFocusHz(0);
        }
    }
}
bool modeSelected(const App& a, const ModeDef& m) {
    if (txViewFlag()) return txModeHighlighted(m);
    if (int k = 0; autodetRow(m.subId, &k)) return autodetActive(a, k);
    return m.family == a.family && (!m.subId || subIndexOf(m.subId) == a.sub);
}
bool modeMatches(const ModeDef& m, const char* q) {
    if (!q || !*q) return true;
    auto has = [&](const char* s) {
        if (!s) return false;
        std::string h(s), n(q);
        for (auto& c : h) c = (char)tolower((unsigned char)c);
        for (auto& c : n) c = (char)tolower((unsigned char)c);
        return h.find(n) != std::string::npos;
    };
    return has(m.name) || has(m.sub) || has(tr(m.sub)) || has(m.blurb) || has(m.keys);
}
// a search box at the top of a mode drop-down; returns the query
const char* modeSearchBox() {
    static char q[32] = "";
    if (ImGui::IsWindowAppearing()) { q[0] = 0; ImGui::SetKeyboardFocusHere(); }
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##modeq", tr("search (FT8, LoRa, APRS...)"), q, sizeof q);
    return q;
}

// Mode selector: the modes in their groups (kGroupNames) as one segmented control each; a drop-down when the window is too narrow for them all
void standardSwitch(App& a, float reserve) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float h = ImGui::GetFrameHeight() - 2 * gUi;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const ModeDef* cur = &kModes[0];
    for (const auto& m : allModes()) if (modeSelected(a, m)) cur = &m;

    std::vector<float> segW((size_t)kNumModes), segX((size_t)kNumModes);   // one per mode, however many there are
    float capX[kNumGroups] = {}, grpL[kNumGroups] = {}, grpR[kNumGroups] = {}, capW[kNumGroups];
    for (int g = 0; g < kNumGroups; g++) capW[g] = ImGui::CalcTextSize(tr(kGroupNames[g])).x;
    float x = p.x;
    for (int g = 0; g < kNumGroups; g++) {
        if (!modeGroupListed(a, g)) { grpL[g] = grpR[g] = capX[g] = x; capW[g] = 0; continue; }   // Modes shown: a hidden group takes no room
        capX[g] = x; x += capW[g] + 8 * gUi;
        grpL[g] = x;
        for (int i = 0; i < kNumModes; i++) if (kModes[i].group == g && modeListed(a, kModes[i])) { segW[i] = ImGui::CalcTextSize(kModes[i].name).x + 22 * gUi; segX[i] = x; x += segW[i]; }
        grpR[g] = x;
        x += 18 * gUi;
    }
    const float total = x - 18 * gUi - p.x;
    const float room = ImGui::GetContentRegionAvail().x - std::max(150 * gUi, reserve);   // keep the right-hand buttons clear (reserve: their width, #139 #424)
    if (total > room || getenv("DECT2_NARROW")) {   // too narrow: one drop-down with the same groups
        gSwitchWidth = 170 * gUi;
        ImGui::SetNextItemWidth(gSwitchWidth);
        if (ImGui::BeginCombo("##mode", cur->name)) {
            const char* q = modeSearchBox();
            for (int g = 0; g < kNumGroups; g++) {
                if (!modeGroupListed(a, g, q)) continue;
                ImGui::Separator();
                ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(kGroupCols[g]), "%s", tr(kGroupNames[g]));
                for (const auto& m : allModes()) if (m.group == g && modeListed(a, m, q)) {
                    ImGui::PushID(&m);
                    if (ImGui::Selectable(modeHiddenNow(a, m) ? (std::string(m.name) + " (" + tr("hidden") + ")").c_str() : m.name, modeSelected(a, m))) selectMode(a, m.family, m.subId);
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s%s", tr(m.tip), modeCreditsLine(m.name).c_str());
                    ImGui::PopID();
                }
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine(0, 14 * gUi);
        // the blurb only where it leaves the right-hand buttons their room; text under a button would hide it
        if (reserve <= 0 || ImGui::CalcTextSize(tr(cur->blurb)).x <= ImGui::GetContentRegionAvail().x - reserve) {
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("%s", tr(cur->blurb));
        } else ImGui::Dummy(ImVec2(0, 0));
        return;
    }
    gSwitchWidth = total;
    ImGui::AlignTextToFramePadding();
    for (int g = 0; g < kNumGroups; g++) {
        if (!modeGroupListed(a, g)) continue;
        const ImVec2 ts = ImGui::CalcTextSize(tr(kGroupNames[g]));
        dl->AddText(ImVec2(capX[g], p.y + (h - ts.y) * 0.5f), (kGroupCols[g] & 0x00FFFFFF) | 0xB0000000, tr(kGroupNames[g]));
        dl->AddRectFilled(ImVec2(grpL[g], p.y), ImVec2(grpR[g], p.y + h), IM_COL32(18, 22, 28, 255), 3.f);
        dl->AddRect(ImVec2(grpL[g], p.y), ImVec2(grpR[g], p.y + h), IM_COL32(52, 60, 72, 255), 3.f);
    }
    int selPos = 0;
    for (int i = 0; i < kNumModes; i++) if (modeSelected(a, kModes[i])) selPos = i;
    static float knobX = -1, knobW = 0;
    if (knobX < 0) { knobX = segX[selPos]; knobW = segW[selPos]; }
    knobX += (segX[selPos] - knobX) * 0.35f; knobW += (segW[selPos] - knobW) * 0.35f;
    dl->AddRectFilled(ImVec2(knobX + 2 * gUi, p.y + 2 * gUi), ImVec2(knobX + knobW - 2 * gUi, p.y + h - 2 * gUi), kModes[selPos].col, 3.f * gUi);
    for (int i = 0; i < kNumModes; i++) {
        if (!modeListed(a, kModes[i])) continue;
        ImGui::SetCursorScreenPos(ImVec2(segX[i], p.y));
        ImGui::PushID(i);
        if (ImGui::InvisibleButton("##seg", ImVec2(segW[i], h))) selectMode(a, kModes[i].family, kModes[i].subId);
        const bool hov = ImGui::IsItemHovered();
        if (hov) ImGui::SetTooltip("%s%s", tr(kModes[i].tip), modeCreditsLine(kModes[i].name).c_str());
        ImGui::PopID();
        const ImVec2 ts = ImGui::CalcTextSize(kModes[i].name);
        dl->AddText(ImVec2(segX[i] + (segW[i] - ts.x) * 0.5f, p.y + (h - ts.y) * 0.5f), modeSelected(a, kModes[i]) ? IM_COL32(255, 255, 255, 255) : hov ? IM_COL32(220, 228, 236, 255) : IM_COL32(140, 152, 166, 255), kModes[i].name);
    }
    ImGui::SetCursorScreenPos(ImVec2(p.x + total + 14 * gUi, p.y));
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", tr(cur->blurb));
    // the cursor to the line below: a Dummy after the move, as a bare SetCursorScreenPos at the end of a pane does not extend it and ImGui asserts (a Debug build, #104)
    ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + h));
    ImGui::Dummy(ImVec2(0, 0));
}
