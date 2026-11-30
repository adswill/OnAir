// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// TBS Crossfire screens (receive only, identification and measurements only): the links recognised, with the band, the hop channels heard, the packet rate
// and the signal level. The Crossfire radio protocol is not published, so no packet is decoded.
#include "app.h"
#include "i18n/i18n.h"
#include "../rclink/rc_chart.h"
#include "dect2/common/time_fmt.h"
#include "dect2/rclink/rc_proto.h"
#include "dect2/rclink/rc_rx.h"
#include "dect2/rclink/rc_tel.h"
#include "dect2/rclink/rc_trend.h"
#include <cfloat>
#include <cstdio>
#include <string>

namespace {

using rcui::chart;

struct State {
    int view = 0;
    dect2::ReportTrend level;   // the Trends view: the signal level of each Crossfire report (sampled while the tab is open)
} S;

bool live(const App& a) { return a.rx.standard == 907; }   // the engine reports its standard code minus one (engine standard 908)

// the newest Crossfire report is the first one in the frame list (newest first); each report is sampled once
void sample(const App& a) {
    if (!live(a)) return;
    for (const auto& fr : a.rx.rclink.frames) if (fr.proto == dect2::rclink::Crossfire) { S.level.add(fr.timeSec, fr.snrDb); break; }
}

// the measured figures of a link, read back from the sentence the receiver writes ("TBS Crossfire, 150 Hz packet rate (FSK mode), hopping on 38 channels over 9.9 MHz, ...")
struct Facts { double rateHz = 0, spanMhz = 0; int channels = 0; bool ok = false; };
Facts factsOf(const std::string& detail) {
    Facts f;
    f.ok = std::sscanf(detail.c_str(), "TBS Crossfire, %lf Hz packet rate (FSK mode), hopping on %d channels over %lf MHz", &f.rateHz, &f.channels, &f.spanMhz) == 3;
    return f;
}

void banner(App& a) {
    ImGui::AlignTextToFramePadding();
    char cl[40]; snprintf(cl, sizeof cl, "%s##xfclr", tr("Clear"));
    if (ImGui::Button(cl)) a.engine.crossfire().clearResults();
    flowNext(10 * gUi);
    if (ImGui::CollapsingHeader(trw("About this mode"))) {
        ImGui::PushTextWrapPos(0);
        ImGui::TextDisabled("%s", tr("Identification and measurements only: the Crossfire radio protocol is not published, so no packet is decoded and nothing is shown of what the link carries. A link is named only when its hop pattern matches the 150 Hz mode. Use a capture of at least 6 Msps so enough hop channels are heard."));
        ImGui::PopTextWrapPos();
    }
    flowEnd();
}

void linksView(App& a) {
    const auto& dv = a.rx.rclink.devices;
    if (!ImGui::BeginTable("##xfl", 6, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_BordersInnerV, ImVec2(0, ImGui::GetContentRegionAvail().y))) return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn(tr("Band")); ImGui::TableSetupColumn(tr("Packet rate")); ImGui::TableSetupColumn(tr("Hop channels heard"));
    ImGui::TableSetupColumn(tr("Spread")); ImGui::TableSetupColumn(tr("Heard"), ImGuiTableColumnFlags_WidthStretch); ImGui::TableSetupColumn(tr("Level"));
    ImGui::TableHeadersRow();
    for (const auto& d : dv) {
        if (d.proto != dect2::rclink::Crossfire) continue;
        const Facts f = factsOf(d.lastDetail);
        ImGui::TableNextRow();
        ImGui::TableNextColumn(); ImGui::TextUnformatted(d.id.c_str());
        ImGui::TableNextColumn(); if (f.ok) ImGui::Text("%.0f Hz", f.rateHz); else ImGui::TextDisabled("-");
        ImGui::TableNextColumn(); if (f.ok) ImGui::Text("%d", f.channels); else ImGui::TextDisabled("-");
        ImGui::TableNextColumn(); if (f.ok) ImGui::Text("%.1f MHz", f.spanMhz); else ImGui::TextDisabled("-");
        ImGui::TableNextColumn(); ImGui::TextDisabled("%s, %llux", dect2::timefmt::clock(d.lastSeen).c_str(), (unsigned long long)d.count);
        float lvl = -200; for (const auto& fr : a.rx.rclink.frames) if (fr.proto == dect2::rclink::Crossfire && fr.id == d.id) { lvl = fr.snrDb; break; }
        ImGui::TableNextColumn(); if (lvl > -199) ImGui::Text("%.0f dB", lvl); else ImGui::TextDisabled("-");
    }
    ImGui::EndTable();
    if (dv.empty()) ImGui::TextDisabled("%s", tr("no Crossfire link heard yet"));
}

void identificationsView(App& a) {
    const auto& fr = a.rx.rclink.frames;
    if (!ImGui::BeginTable("##xff", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_BordersInnerV, ImVec2(0, ImGui::GetContentRegionAvail().y))) return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("UTC"); ImGui::TableSetupColumn(tr("Band")); ImGui::TableSetupColumn("MHz"); ImGui::TableSetupColumn(tr("Level"));
    ImGui::TableSetupColumn(tr("What was measured"), ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableHeadersRow();
    ImGui::PushFont(a.mono, 0);
    for (const auto& f : fr) {
        if (f.proto != dect2::rclink::Crossfire) continue;
        ImGui::TableNextRow();
        ImGui::TableNextColumn(); ImGui::TextDisabled("%s", dect2::timefmt::clock(f.utc).c_str());
        ImGui::TableNextColumn(); ImGui::TextUnformatted(f.id.c_str());
        ImGui::TableNextColumn(); ImGui::Text("%.3f", f.freqHz / 1e6);
        ImGui::TableNextColumn(); ImGui::Text("%.0f dB", f.snrDb);
        ImGui::TableNextColumn(); ImGui::PushTextWrapPos(0); ImGui::TextUnformatted(f.detail.c_str()); ImGui::PopTextWrapPos();
    }
    ImGui::PopFont();
    ImGui::EndTable();
}

void trendsView() {
    chart(tr("Signal level of the newest report (dB)"), S.level.values(), FLT_MAX, FLT_MAX);
}

void tab(App& a) {
    sample(a);
    banner(a);
    ImGui::Spacing();
    subNav("xfv", S.view, {"Links", "Measurements", "Trends"});
    if (!live(a)) { ImGui::TextDisabled("%s", a.engine.running() ? tr("starting") : tr("stopped")); return; }
    if (S.view == 0) linksView(a); else if (S.view == 1) identificationsView(a); else trendsView();
}

void list(App& a) {
    if (!live(a)) { ImGui::TextDisabled("%s", a.engine.running() ? tr("starting") : tr("stopped")); return; }
    const auto& dv = a.rx.rclink.devices;
    if (!ImGui::BeginTable("##xfs", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit, ImVec2(0, ImGui::GetContentRegionAvail().y))) return;
    ImGui::TableSetupColumn(tr("Band")); ImGui::TableSetupColumn(tr("Heard"), ImGuiTableColumnFlags_WidthStretch);
    for (const auto& d : dv) {
        if (d.proto != dect2::rclink::Crossfire) continue;
        ImGui::TableNextRow();
        ImGui::TableNextColumn(); ImGui::TextUnformatted(d.id.c_str());
        ImGui::TableNextColumn(); ImGui::TextDisabled("%s, %llux", dect2::timefmt::clock(d.lastSeen).c_str(), (unsigned long long)d.count);
    }
    ImGui::EndTable();
}

void receiver(App& a) {
    if (!live(a)) { ImGui::TextDisabled("%s", a.engine.running() ? tr("starting") : tr("stopped")); return; }
    const dect2::RcTelemetry& t = a.rx.rclink;
    auto kv = [&](const char* k, const char* fmt, auto... v) { ImGui::TextDisabled("%s", k); kvColumn(130 * gUi); ImGui::PushFont(a.mono, 0); ImGui::PushTextWrapPos(0); ImGui::Text(fmt, v...); ImGui::PopTextWrapPos(); ImGui::PopFont(); };
    kv(tr("state"), "%s", dect2::rcSummary(t).c_str());
    kv(tr("links"), "%zu", t.devices.size());
    kv(tr("bursts"), "%llu", (unsigned long long)t.bursts);
    kv(tr("input"), "%.3f Msps", t.inputRate / 1e6);
    kv(tr("signal time"), "%.1f s", t.timeSec);
}

void status(App& a) {
    const bool run = a.engine.running(), on = live(a);
    const SignalStats& st = a.spec.stats;
    const AdcStatus adc = classifyAdc(st.rmsDbfs, st.peak, st.clipFraction);
    lamp("IQ", run ? (adc == AdcStatus::Overload ? 3 : (adc == AdcStatus::Good ? 1 : 2)) : 0, (int)Ic::Wave); flowNext(12 * gUi);
    lamp(tr("Burst"), !on ? 0 : a.rx.rclink.state >= 1 ? 1 : 0); flowNext(10 * gUi);
    lamp(tr("Link"), !on ? 0 : a.rx.rclink.dataValid ? 1 : 0); flowNext(10 * gUi);
    ImGui::TextDisabled("|"); flowNext(10 * gUi);
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", tr("State")); ImGui::SameLine(0, 5 * gUi);
    ImGui::PushFont(a.mono, 0); ImGui::TextUnformatted(!on ? (run ? tr("starting") : tr("stopped")) : dect2::rcSummary(a.rx.rclink).c_str()); ImGui::PopFont();
}

void summary(const App& a, std::string& l1, std::string& l2) {
    l1 = "TBS Crossfire";
    if (live(a)) l2 = dect2::rcSummary(a.rx.rclink);
}

} // namespace

extern const ModeUi kCrossfireUi;
const ModeUi kCrossfireUi = {.sideTitle = "LINKS", .tabName = "Crossfire", .tabIcon = Ic::Radio, .tab = tab, .receiver = receiver, .list = list, .status = status, .summary = summary};
