// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// MOBITEX (receive only) screens: the frames heard (time, sync word, base station, block count, CRC, data in hex and ASCII)
// and the sync words learned from the signal.
#include "dect2/common/time_fmt.h"
#include "app.h"
#include "gfx/gfx.h"
#include "i18n/i18n.h"
#include "dect2/mobitex/mobitex_rcv.h"
#include "dect2/mobitex/mobitex_tel.h"
#include "ui/ui_common.h"
#include <cstdio>
#include <string>

namespace {

bool live(const App& a) { return a.rx.standard == 911; }   // the engine reports its standard code minus one

std::string learnedText(const dect2::MobitexTelemetry& t) {
    if (t.learned.empty()) return tr("none yet");
    std::string s;
    char b[16];
    for (uint16_t w : t.learned) { snprintf(b, sizeof b, "%s%04X", s.empty() ? "" : ", ", w); s += b; }
    return s;
}

void presets(App& a) {
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", tr("MOBITEX: receive only, 8 kbit/s GMSK, the frequency is set in the tuning bar"));
    flowNext(8 * gUi);
    char cl[40]; snprintf(cl, sizeof cl, "%s##mobclr", tr("Clear"));
    if (ImGui::Button(cl)) a.engine.mobitexRx().clearResults();
    flowEnd();
}

void framesView(App& a) {
    const auto& fr = a.rx.mobitexTel.frames;
    if (!ImGui::BeginTable("##mobf", 6, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_BordersInnerV, ImVec2(0, ImGui::GetContentRegionAvail().y))) return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn(tr("Time")); ImGui::TableSetupColumn(tr("Sync word")); ImGui::TableSetupColumn(tr("Base"));
    ImGui::TableSetupColumn(tr("Blocks")); ImGui::TableSetupColumn(tr("CRC ok"));
    ImGui::TableSetupColumn(tr("Data (hex and ASCII)"), ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableHeadersRow();
    for (const auto& f : fr) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn(); ImGui::TextDisabled("%s", dect2::timefmt::clock(f.utc).c_str());
        ImGui::TableNextColumn(); ImGui::Text("%04X", (unsigned)f.sync);
        ImGui::TableNextColumn(); ImGui::Text("%d", f.base);
        ImGui::TableNextColumn(); ImGui::Text("%d", f.blocks);
        ImGui::TableNextColumn(); ImGui::Text("%d / %d", f.crcOk, f.blocks);
        ImGui::TableNextColumn(); ImGui::PushTextWrapPos(0); ImGui::PushFont(a.mono, 0); ImGui::TextUnformatted(f.hex.c_str()); ImGui::PopFont(); ImGui::TextDisabled("%s", f.ascii.c_str()); ImGui::PopTextWrapPos();
    }
    ImGui::EndTable();
    if (fr.empty()) ImGui::TextDisabled("%s", tr("no frame yet"));
}

void tab(App& a) {
    presets(a);
    ImGui::Spacing();
    if (!live(a)) { ImGui::TextDisabled("%s", a.engine.running() ? tr("starting") : tr("stopped")); return; }
    framesView(a);
}

void list(App& a) {
    if (!live(a)) { ImGui::TextDisabled("%s", a.engine.running() ? tr("starting") : tr("stopped")); return; }
    const auto& fr = a.rx.mobitexTel.frames;
    for (const auto& f : fr) {
        ImGui::PushFont(a.mono, 0); ImGui::TextDisabled("%s", dect2::timefmt::clock(f.utc).c_str()); ImGui::PopFont();
        ImGui::SameLine(); ImGui::PushTextWrapPos(0);
        ImGui::Text("%s %04X: base %d, %d / %d blocks ok", tr("frame"), (unsigned)f.sync, f.base, f.crcOk, f.blocks);
        ImGui::PopTextWrapPos();
    }
    if (fr.empty()) ImGui::TextDisabled("%s", tr("no frame yet"));
}

void receiver(App& a) {
    if (!live(a)) { ImGui::TextDisabled("%s", a.engine.running() ? tr("starting") : tr("stopped")); return; }
    const dect2::MobitexTelemetry& t = a.rx.mobitexTel;
    auto kv = [&](const char* k, const char* fmt, auto... x) { ImGui::TextDisabled("%s", k); kvColumn(130 * gUi); ImGui::PushFont(a.mono, 0); ImGui::PushTextWrapPos(0); ImGui::Text(fmt, x...); ImGui::PopTextWrapPos(); ImGui::PopFont(); };
    kv(tr("state"), "%s", dect2::mobitexSummary(t).c_str());
    kv(tr("input"), "%.3f Msps, %.1f dBFS", t.inputRate / 1e6, t.levelDb);
    kv(tr("Learned sync"), "%s", learnedText(t).c_str());
    kv(tr("signal time"), "%.1f s", t.timeSec);
}

void status(App& a) {
    const bool run = a.engine.running(), on = live(a);
    const SignalStats& st = a.spec.stats;
    const AdcStatus adc = classifyAdc(st.rmsDbfs, st.peak, st.clipFraction);
    lamp("IQ", run ? (adc == AdcStatus::Overload ? 3 : (adc == AdcStatus::Good ? 1 : 2)) : 0, (int)Ic::Wave); flowNext(12 * gUi);
    lamp(tr("Frames"), !on ? 0 : a.rx.mobitexTel.dataValid ? 1 : 0); flowNext(10 * gUi);
    ImGui::TextDisabled("|"); flowNext(10 * gUi);
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", tr("State")); ImGui::SameLine(0, 5 * gUi);
    ImGui::PushFont(a.mono, 0); ImGui::TextUnformatted(!on ? (run ? tr("starting") : tr("stopped")) : dect2::mobitexSummary(a.rx.mobitexTel).c_str()); ImGui::PopFont();
}

void summary(const App& a, std::string& l1, std::string& l2) {
    l1 = "MOBITEX";
    if (live(a)) l2 = dect2::mobitexSummary(a.rx.mobitexTel);
}

} // namespace

extern const ModeUi kMobitexUi;
const ModeUi kMobitexUi = {.sideTitle = "FRAMES", .tabName = "MOBITEX", .tabIcon = Ic::Radio, .tab = tab, .receiver = receiver, .list = list, .status = status, .summary = summary};
