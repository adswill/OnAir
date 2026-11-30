// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// LR-FHSS screens (receive only): the decoded packets (time, hop pattern, DevAddr, frame counter, port) and the channel width choice.
#include "dect2/common/time_fmt.h"
#include "app.h"
#include "state/results_export.h"
#include "gfx/gfx.h"
#include "i18n/i18n.h"
#include "dect2/lrfhss/lrfhss_rx.h"
#include "dect2/lrfhss/lrfhss_tel.h"
#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

namespace {

struct State { int view = 0; int width = 0; bool applied = false; } S;   // width: 0 Auto, 1 137, 2 336, 3 1523 kHz

const int kWidthKhz[4] = {0, 137, 336, 1523};

bool live(const App& a) { return a.rx.standard == 904; }   // the engine reports its standard code minus one

void presets(App& a) {
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", tr("Channel width"));
    ImGui::SameLine();
    const char* names[4] = {tr("Auto"), "137 kHz", "336 kHz", "1523 kHz"};
    ImGui::SetNextItemWidth(110 * gUi);
    bool changed = !S.applied;
    if (ImGui::BeginCombo("##lrfw", names[S.width])) {
        for (int i = 0; i < 4; i++) if (ImGui::Selectable(names[i], i == S.width)) { S.width = i; changed = true; }
        ImGui::EndCombo();
    }
    if (changed) { a.engine.lrfhss().setOcwKhz(kWidthKhz[S.width]); S.applied = true; }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Auto tries every channel width. The 1523 kHz width needs a sample rate of 2 Msps or more."));
    flowNext(8 * gUi);
    char cl[40]; snprintf(cl, sizeof cl, "%s##lrfclr", tr("Clear"));
    if (ImGui::Button(cl)) a.engine.lrfhss().clearResults();
    flowEnd();
}

void packetsView(App& a) {
    const auto& pk = a.rx.lrfhss.packets;
    static std::string saveNote;
    resexp::Table x;
    x.cols = {"utc", "width_khz", "seq", "hop_count", "hop_pattern", "devaddr", "counter", "port", "frame"};
    for (const auto& p : pk) {
        char dev[16] = "";
        if (p.lorawan) snprintf(dev, sizeof dev, "%08X", (unsigned)p.devAddr);
        x.add({dect2::timefmt::format(p.utc, dect2::timefmt::Zone::Utc, dect2::timefmt::Style::DateClock, false), std::to_string(p.ocwKhz),
               std::to_string(p.seqId), std::to_string(p.hopCount), p.hops, dev, p.lorawan ? std::to_string(p.fcnt) : "",
               p.lorawan && p.fport >= 0 ? std::to_string(p.fport) : "", p.summary},
              (double)p.utc);
    }
    resexp::saveButton(x, "lrfhss_packets", saveNote, "svlrfp");
    if (!saveNote.empty()) { ImGui::SameLine(); ImGui::TextDisabled("%s", saveNote.c_str()); }
    if (!ImGui::BeginTable("##lrfp", 7, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_BordersInnerV, ImVec2(0, ImGui::GetContentRegionAvail().y))) return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("UTC"); ImGui::TableSetupColumn(tr("Width")); ImGui::TableSetupColumn(tr("Hop pattern"));
    ImGui::TableSetupColumn("DevAddr"); ImGui::TableSetupColumn(tr("Counter")); ImGui::TableSetupColumn(tr("Port"));
    ImGui::TableSetupColumn(tr("Frame"), ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableHeadersRow();
    for (const auto& p : pk) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn(); ImGui::TextDisabled("%s", dect2::timefmt::clock(p.utc).c_str());
        ImGui::TableNextColumn(); ImGui::Text("%d kHz", p.ocwKhz);
        ImGui::TableNextColumn(); ImGui::Text("#%d, %d hops", p.seqId, p.hopCount);
        if (ImGui::IsItemHovered() && !p.hops.empty()) ImGui::SetTooltip("%s", p.hops.c_str());
        ImGui::TableNextColumn(); if (p.lorawan) ImGui::Text("%08X", (unsigned)p.devAddr); else ImGui::TextDisabled("-");
        ImGui::TableNextColumn(); if (p.lorawan) ImGui::Text("%u", (unsigned)p.fcnt); else ImGui::TextDisabled("-");
        ImGui::TableNextColumn(); if (p.lorawan && p.fport >= 0) ImGui::Text("%d", p.fport); else ImGui::TextDisabled("-");
        ImGui::TableNextColumn(); ImGui::PushTextWrapPos(0); ImGui::TextUnformatted(p.summary.c_str()); ImGui::PopTextWrapPos();
    }
    ImGui::EndTable();
    if (pk.empty()) ImGui::TextDisabled("%s", tr("no packet yet"));
}

void tab(App& a) {
    presets(a);
    ImGui::Spacing();
    subNav("lrfv", S.view, {"Packets"});
    if (!live(a)) { ImGui::TextDisabled("%s", a.engine.running() ? tr("starting") : tr("stopped")); return; }
    packetsView(a);
}

void list(App& a) {
    if (!live(a)) { ImGui::TextDisabled("%s", a.engine.running() ? tr("starting") : tr("stopped")); return; }
    const auto& pk = a.rx.lrfhss.packets;
    for (const auto& p : pk) { ImGui::PushFont(a.mono, 0); ImGui::TextDisabled("%s", dect2::timefmt::clock(p.utc).c_str()); ImGui::PopFont(); ImGui::SameLine(); ImGui::PushTextWrapPos(0); ImGui::TextUnformatted(p.summary.c_str()); ImGui::PopTextWrapPos(); }
    if (pk.empty()) ImGui::TextDisabled("%s", tr("nothing heard yet"));
}

void receiver(App& a) {
    if (!live(a)) { ImGui::TextDisabled("%s", a.engine.running() ? tr("starting") : tr("stopped")); return; }
    const dect2::LrfhssTelemetry& t = a.rx.lrfhss;
    auto kv = [&](const char* k, const char* fmt, auto... x) { ImGui::TextDisabled("%s", k); kvColumn(130 * gUi); ImGui::PushFont(a.mono, 0); ImGui::PushTextWrapPos(0); ImGui::Text(fmt, x...); ImGui::PopTextWrapPos(); ImGui::PopFont(); };
    kv(tr("state"), "%s", dect2::lrfhssSummary(t).c_str());
    kv(tr("input"), "%.3f Msps, %.1f dBFS", t.inputRate / 1e6, t.levelDb);
    kv(tr("signal time"), "%.1f s", t.timeSec);
}

void status(App& a) {
    const bool run = a.engine.running(), on = live(a);
    const SignalStats& st = a.spec.stats;
    const AdcStatus adc = classifyAdc(st.rmsDbfs, st.peak, st.clipFraction);
    StatusPanel panel;
    lamp("IQ", run ? (adc == AdcStatus::Overload ? 3 : (adc == AdcStatus::Good ? 1 : 2)) : 0, (int)Ic::Wave); flowNext(12 * gUi);
    lamp(tr("Packets"), !on ? 0 : a.rx.lrfhss.dataValid ? 1 : 0); flowNext(10 * gUi);
    ImGui::TextDisabled("|"); flowNext(10 * gUi);
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", tr("State")); ImGui::SameLine(0, 5 * gUi);
    ImGui::PushFont(a.mono, 0); ImGui::TextUnformatted(!on ? (run ? tr("starting") : tr("stopped")) : dect2::lrfhssSummary(a.rx.lrfhss).c_str()); ImGui::PopFont();
}

void summary(const App& a, std::string& l1, std::string& l2) {
    l1 = "LR-FHSS";
    if (live(a)) l2 = dect2::lrfhssSummary(a.rx.lrfhss);
}

} // namespace

extern const ModeUi kLrfhssUi;
const ModeUi kLrfhssUi = {.sideTitle = "PACKETS", .tabName = "LR-FHSS", .tabIcon = Ic::Radio, .tab = tab, .receiver = receiver, .list = list, .status = status, .summary = summary};
