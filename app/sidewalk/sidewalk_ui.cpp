// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Amazon Sidewalk screens (receive only): the frame headers heard (time, channel, kind, addresses, sequence, length), the beacons and the events. Payloads are encrypted.
#include "dect2/common/time_fmt.h"
#include "app.h"
#include "state/results_export.h"
#include "gfx/gfx.h"
#include "i18n/i18n.h"
#include "dect2/sidewalk/sidewalk_rx.h"
#include "dect2/sidewalk/sidewalk_tel.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace {

struct State { int view = 0; } S;

bool live(const App& a) { return a.rx.standard == 906; }   // the engine reports its standard code minus one (engine standard 907)

void presets(App& a) {
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", tr("Sidewalk: payloads are encrypted, headers only. 900 MHz band, 200 kHz channels, all heard at once"));
    flowNext(8 * gUi);
    char cl[40]; snprintf(cl, sizeof cl, "%s##swclr", tr("Clear"));
    if (ImGui::Button(cl)) a.engine.sidewalk().clearResults();
    flowEnd();
}

void packetsView(App& a) {
    const auto& pk = a.rx.sidewalk.packets;
    static std::string saveNote;
    resexp::Table x;
    x.cols = {"utc", "channel", "channel_mhz", "level_db", "kind", "from", "to", "sequence", "payload_len", "hop_seed", "hop_number"};
    char from[24], to[24];
    for (const auto& p : pk) {
        from[0] = to[0] = '\0';
        if (p.beacon) { snprintf(from, sizeof from, "%llX", (unsigned long long)p.gwId); snprintf(to, sizeof to, "%llX", (unsigned long long)p.panId); }
        else if (p.hasAddr) { snprintf(from, sizeof from, "%llX", (unsigned long long)p.src); snprintf(to, sizeof to, "%llX", (unsigned long long)p.dst); }
        x.add({dect2::timefmt::format(p.utc, dect2::timefmt::Zone::Utc, dect2::timefmt::Style::DateClock, false), std::to_string(p.channel),
               resexp::num(p.chanMhz, 1), resexp::num(p.rssiDb, 0), p.kind, from, to,
               p.beacon ? "" : p.hasAddr ? std::to_string(p.seqNum) : "", p.hasAddr ? std::to_string(p.payloadLen) : "",
               p.beacon ? std::to_string(p.hopSeed) : "", p.beacon ? std::to_string(p.hopSeq) : ""},
              (double)p.utc);
    }
    resexp::saveButton(x, "sidewalk_packets", saveNote, "svswp");
    if (!saveNote.empty()) { ImGui::SameLine(); ImGui::TextDisabled("%s", saveNote.c_str()); }
    if (!ImGui::BeginTable("##swp", 7, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_BordersInnerV, ImVec2(0, ImGui::GetContentRegionAvail().y))) return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("UTC"); ImGui::TableSetupColumn(tr("Channel")); ImGui::TableSetupColumn(tr("Level")); ImGui::TableSetupColumn(tr("Kind"));
    ImGui::TableSetupColumn(tr("From")); ImGui::TableSetupColumn(tr("To")); ImGui::TableSetupColumn(tr("Sequence and length"), ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableHeadersRow();
    for (const auto& p : pk) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn(); ImGui::TextDisabled("%s", dect2::timefmt::clock(p.utc).c_str());
        ImGui::TableNextColumn(); if (p.channel >= 0) ImGui::Text("%d  %.1f MHz", p.channel, p.chanMhz); else ImGui::Text("%.1f MHz", p.chanMhz);
        ImGui::TableNextColumn(); ImGui::Text("%.0f dB", p.rssiDb);
        ImGui::TableNextColumn(); ImGui::TextUnformatted(p.kind.c_str());
        ImGui::TableNextColumn(); if (p.beacon) ImGui::Text("%s %llX", tr("gateway"), (unsigned long long)p.gwId); else if (p.hasAddr) ImGui::Text("%llX", (unsigned long long)p.src); else ImGui::TextDisabled("-");
        ImGui::TableNextColumn(); if (p.beacon) ImGui::Text("%s %llX", tr("network"), (unsigned long long)p.panId); else if (p.hasAddr) ImGui::Text("%llX", (unsigned long long)p.dst); else ImGui::TextDisabled("-");
        ImGui::TableNextColumn();
        if (p.beacon) ImGui::Text("%s %u, %s %d", tr("hop seed"), (unsigned)p.hopSeed, tr("hop number"), p.hopSeq);
        else if (p.hasAddr) ImGui::Text("#%u, %d %s (%s)", (unsigned)p.seqNum, p.payloadLen, tr("bytes"), tr("encrypted"));
        else ImGui::TextDisabled("-");
    }
    ImGui::EndTable();
    if (pk.empty()) ImGui::TextDisabled("%s", tr("no packet yet"));
}

void beaconsView(App& a) {
    // the newest beacon of every gateway / network pair
    struct B { uint64_t gw, pan; int ch; double mhz; int64_t utc; int n; };
    std::vector<B> bs;
    for (const auto& p : a.rx.sidewalk.packets) {
        if (!p.beacon) continue;
        bool f = false;
        for (auto& b : bs) if (b.gw == p.gwId && b.pan == p.panId) { b.n++; f = true; break; }
        if (!f) bs.push_back({p.gwId, p.panId, p.channel, p.chanMhz, p.utc, 1});
    }
    if (!ImGui::BeginTable("##swb", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_BordersInnerV, ImVec2(0, ImGui::GetContentRegionAvail().y))) return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn(tr("Last heard")); ImGui::TableSetupColumn(tr("Gateway")); ImGui::TableSetupColumn(tr("Network")); ImGui::TableSetupColumn(tr("Channel")); ImGui::TableSetupColumn(tr("Beacons heard"), ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableHeadersRow();
    for (const auto& b : bs) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn(); ImGui::TextDisabled("%s", dect2::timefmt::clock(b.utc).c_str());
        ImGui::TableNextColumn(); ImGui::Text("%llX", (unsigned long long)b.gw);
        ImGui::TableNextColumn(); ImGui::Text("%llX", (unsigned long long)b.pan);
        ImGui::TableNextColumn(); ImGui::Text("%.1f MHz", b.mhz);
        ImGui::TableNextColumn(); ImGui::Text("%d", b.n);
    }
    ImGui::EndTable();
    if (bs.empty()) ImGui::TextDisabled("%s", tr("no beacon yet"));
}

void eventsView(App& a) {
    const auto& ev = a.rx.sidewalk.events;
    if (!ImGui::BeginTable("##swe", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_BordersInnerV, ImVec2(0, ImGui::GetContentRegionAvail().y))) return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("UTC"); ImGui::TableSetupColumn(tr("Event"), ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableHeadersRow();
    for (const auto& e : ev) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn(); ImGui::TextDisabled("%s", dect2::timefmt::clock(e.utc).c_str());
        ImGui::TableNextColumn(); ImGui::PushTextWrapPos(0); ImGui::TextUnformatted(e.text.c_str()); ImGui::PopTextWrapPos();
    }
    ImGui::EndTable();
    if (ev.empty()) ImGui::TextDisabled("%s", tr("nothing heard yet"));
}

void tab(App& a) {
    presets(a);
    ImGui::Spacing();
    subNav("swv", S.view, {"Packets", "Beacons", "Events"});
    if (!live(a)) { ImGui::TextDisabled("%s", a.engine.running() ? tr("starting") : tr("stopped")); return; }
    if (S.view == 0) packetsView(a); else if (S.view == 1) beaconsView(a); else eventsView(a);
}

void list(App& a) {
    if (!live(a)) { ImGui::TextDisabled("%s", a.engine.running() ? tr("starting") : tr("stopped")); return; }
    const auto& ev = a.rx.sidewalk.events;
    for (const auto& e : ev) { ImGui::PushFont(a.mono, 0); ImGui::TextDisabled("%s", dect2::timefmt::clock(e.utc).c_str()); ImGui::PopFont(); ImGui::SameLine(); ImGui::PushTextWrapPos(0); ImGui::TextUnformatted(e.text.c_str()); ImGui::PopTextWrapPos(); }
    if (ev.empty()) ImGui::TextDisabled("%s", tr("nothing heard yet"));
}

void receiver(App& a) {
    if (!live(a)) { ImGui::TextDisabled("%s", a.engine.running() ? tr("starting") : tr("stopped")); return; }
    const dect2::SidewalkTelemetry& t = a.rx.sidewalk;
    auto kv = [&](const char* k, const char* fmt, auto... x) { ImGui::TextDisabled("%s", k); kvColumn(130 * gUi); ImGui::PushFont(a.mono, 0); ImGui::PushTextWrapPos(0); ImGui::Text(fmt, x...); ImGui::PopTextWrapPos(); ImGui::PopFont(); };
    kv(tr("state"), "%s", dect2::sidewalkSummary(t).c_str());
    kv(tr("input"), "%.3f Msps, %.1f dBFS", t.inputRate / 1e6, t.levelDb);
    kv(tr("channels"), "%d", t.channelsListened);
    kv(tr("packets"), "%llu ok, %llu bad", (unsigned long long)t.blocksOk, (unsigned long long)t.blocksBad);
    ImGui::TextDisabled("%s", tr("Payloads are encrypted: headers only."));
    kv(tr("signal time"), "%.1f s", t.timeSec);
}

void status(App& a) {
    const bool run = a.engine.running(), on = live(a);
    const SignalStats& st = a.spec.stats;
    const AdcStatus adc = classifyAdc(st.rmsDbfs, st.peak, st.clipFraction);
    StatusPanel panel;
    lamp("IQ", run ? (adc == AdcStatus::Overload ? 3 : (adc == AdcStatus::Good ? 1 : 2)) : 0, (int)Ic::Wave); flowNext(12 * gUi);
    lamp(tr("Packets"), !on ? 0 : a.rx.sidewalk.dataValid ? 1 : 0); flowNext(10 * gUi);
    ImGui::TextDisabled("|"); flowNext(10 * gUi);
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", tr("State")); ImGui::SameLine(0, 5 * gUi);
    ImGui::PushFont(a.mono, 0); ImGui::TextUnformatted(!on ? (run ? tr("starting") : tr("stopped")) : dect2::sidewalkSummary(a.rx.sidewalk).c_str()); ImGui::PopFont();
}

void summary(const App& a, std::string& l1, std::string& l2) {
    l1 = "Amazon Sidewalk";
    if (live(a)) l2 = dect2::sidewalkSummary(a.rx.sidewalk);
}

} // namespace

extern const ModeUi kSidewalkUi;
const ModeUi kSidewalkUi = {.sideTitle = "EVENTS", .tabName = "Sidewalk", .tabIcon = Ic::Radio, .tab = tab, .receiver = receiver, .list = list, .status = status, .summary = summary};
