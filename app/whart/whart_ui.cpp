// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// WirelessHART screens (receive only): networks by network ID, devices by nickname or EUI-64 (the last-heard table), packet types per channel and
// the decoded frames with the advertisements. Payloads are encrypted: only the link and network headers are shown.
#include "dect2/common/time_fmt.h"
#include "app.h"
#include "gfx/gfx.h"
#include "i18n/i18n.h"
#include "dect2/whart/whart_rx.h"
#include "dect2/whart/whart_tel.h"
#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

namespace {

struct State { int view = 0; } S;

bool live(const App& a) { return a.rx.standard == 908; }   // the engine reports its standard code minus one

const char* kTypes[8] = {"ACK", "Advertise", "Keep-Alive", "Disconnect", "-", "-", "-", "Data"};

void note(App& a) {
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", tr("Payloads are encrypted: headers only."));
    flowNext(8 * gUi);
    char cl[40]; snprintf(cl, sizeof cl, "%s##whclr", tr("Clear"));
    if (ImGui::Button(cl)) a.engine.whart().clearResults();
    flowEnd();
}

std::string channels(uint32_t m) {
    std::string s;
    for (int k = 0; k < dect2::kWhChannels; k++) if (m >> k & 1) { if (!s.empty()) s += ' '; s += std::to_string(11 + k); }
    return s.empty() ? "-" : s;
}

void networksView(App& a) {
    const auto& v = a.rx.whart.networks;
    if (!ImGui::BeginTable("##whn", 8, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_BordersInnerV, ImVec2(0, ImGui::GetContentRegionAvail().y))) return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn(tr("Network ID")); ImGui::TableSetupColumn(tr("Devices")); ImGui::TableSetupColumn(tr("Frames")); ImGui::TableSetupColumn(tr("Advertisements"));
    ImGui::TableSetupColumn(tr("Join control")); ImGui::TableSetupColumn(tr("Advertised channels")); ImGui::TableSetupColumn(tr("Heard on"), ImGuiTableColumnFlags_WidthStretch); ImGui::TableSetupColumn(tr("Last heard"));
    ImGui::TableHeadersRow();
    for (const auto& n : v) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn(); ImGui::Text("%04X", n.networkId);
        ImGui::TableNextColumn(); ImGui::Text("%d", n.devices);
        ImGui::TableNextColumn(); ImGui::Text("%llu", (unsigned long long)n.packets);
        ImGui::TableNextColumn(); ImGui::Text("%llu", (unsigned long long)n.adverts);
        ImGui::TableNextColumn(); if (n.joinControl >= 0) ImGui::Text("0x%02X", n.joinControl); else ImGui::TextDisabled("-");
        ImGui::TableNextColumn(); if (n.channelMap) { int c = 0; for (int k = 0; k < 16; k++) c += n.channelMap >> k & 1; ImGui::Text("%d", c); } else ImGui::TextDisabled("-");
        ImGui::TableNextColumn(); ImGui::PushTextWrapPos(0); ImGui::TextUnformatted(channels(n.channelsSeen).c_str()); ImGui::PopTextWrapPos();
        ImGui::TableNextColumn(); ImGui::TextDisabled("%s", dect2::timefmt::clock(n.lastWall).c_str());
    }
    ImGui::EndTable();
    if (v.empty()) ImGui::TextDisabled("%s", tr("no network yet"));
}

void devicesView(App& a) {
    const auto& v = a.rx.whart.devices;
    if (!ImGui::BeginTable("##whd", 8, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_BordersInnerV, ImVec2(0, ImGui::GetContentRegionAvail().y))) return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn(tr("Last heard")); ImGui::TableSetupColumn(tr("Network ID")); ImGui::TableSetupColumn(tr("Nickname")); ImGui::TableSetupColumn("EUI-64");
    ImGui::TableSetupColumn(tr("Role")); ImGui::TableSetupColumn(tr("Channel")); ImGui::TableSetupColumn(tr("Frames")); ImGui::TableSetupColumn(tr("Last frame"), ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableHeadersRow();
    for (const auto& d : v) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn(); ImGui::TextDisabled("%s", dect2::timefmt::clock(d.lastWall).c_str());
        ImGui::TableNextColumn(); ImGui::Text("%04X", d.networkId);
        ImGui::TableNextColumn(); ImGui::TextUnformatted(d.nickname.empty() ? "-" : d.nickname.c_str());
        ImGui::TableNextColumn(); ImGui::TextUnformatted(d.eui64.empty() ? "-" : d.eui64.c_str());
        ImGui::TableNextColumn(); ImGui::TextUnformatted(d.role.c_str());
        ImGui::TableNextColumn(); ImGui::Text("%d", d.channel);
        ImGui::TableNextColumn(); ImGui::Text("%llu", (unsigned long long)d.packets);
        ImGui::TableNextColumn(); ImGui::PushTextWrapPos(0); ImGui::TextUnformatted(d.last.c_str()); ImGui::PopTextWrapPos();
    }
    ImGui::EndTable();
    if (v.empty()) ImGui::TextDisabled("%s", tr("no device yet"));
}

void channelsView(App& a) {
    const auto& t = a.rx.whart;
    if (!ImGui::BeginTable("##whc", 8, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_BordersInnerV, ImVec2(0, ImGui::GetContentRegionAvail().y))) return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn(tr("Channel")); ImGui::TableSetupColumn(tr("In window")); ImGui::TableSetupColumn(tr("WirelessHART frames"));
    ImGui::TableSetupColumn(tr("Other 802.15.4 frames")); ImGui::TableSetupColumn(tr("Share"), ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableHeadersRow();
    uint64_t top = 1;
    for (int k = 0; k < dect2::kWhChannels; k++) top = std::max(top, t.perChannel[k]);
    for (int k = 0; k < dect2::kWhChannels; k++) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn(); ImGui::Text("%d", 11 + k);
        ImGui::TableNextColumn(); ImGui::TextDisabled("%s", (t.channelMask >> k & 1) ? tr("yes") : tr("no"));
        ImGui::TableNextColumn(); ImGui::Text("%llu", (unsigned long long)t.perChannel[k]);
        ImGui::TableNextColumn(); ImGui::Text("%llu", (unsigned long long)t.otherPerChannel[k]);
        ImGui::TableNextColumn(); ImGui::ProgressBar((float)t.perChannel[k] / (float)top, ImVec2(120 * gUi, 0), "");
    }
    ImGui::EndTable();
    ImGui::TextDisabled("%s", tr("Packet types:"));
    for (int i : {0, 1, 2, 3, 7}) { ImGui::SameLine(); ImGui::Text("%s %llu", kTypes[i], (unsigned long long)t.perType[i]); }
}

void framesView(App& a) {
    const auto& v = a.rx.whart.log;
    if (!ImGui::BeginTable("##whf", 7, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_BordersInnerV, ImVec2(0, ImGui::GetContentRegionAvail().y))) return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("UTC"); ImGui::TableSetupColumn(tr("Channel")); ImGui::TableSetupColumn(tr("Network ID")); ImGui::TableSetupColumn(tr("Type"));
    ImGui::TableSetupColumn(tr("Priority")); ImGui::TableSetupColumn(tr("From > to")); ImGui::TableSetupColumn(tr("Frame"), ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableHeadersRow();
    int n = 0;
    for (const auto& f : v) {
        if (n++ >= 300) break;
        ImGui::TableNextRow();
        ImGui::TableNextColumn(); ImGui::TextDisabled("%s", dect2::timefmt::clock(f.wallTime).c_str());
        ImGui::TableNextColumn(); ImGui::Text("%d", f.channel);
        ImGui::TableNextColumn(); ImGui::Text("%04X", f.networkId);
        ImGui::TableNextColumn(); ImGui::TextUnformatted(f.type.c_str());
        ImGui::TableNextColumn(); ImGui::TextUnformatted(f.priority.c_str());
        ImGui::TableNextColumn(); ImGui::Text("%s > %s", f.src.c_str(), f.dst.c_str());
        ImGui::TableNextColumn(); ImGui::PushTextWrapPos(0); ImGui::TextUnformatted(f.info.c_str()); ImGui::PopTextWrapPos();
    }
    ImGui::EndTable();
    if (v.empty()) ImGui::TextDisabled("%s", tr("no frame yet"));
}

void tab(App& a) {
    note(a);
    ImGui::Spacing();
    subNav("whv", S.view, {"Networks", "Devices", "Channels", "Frames"});
    if (!live(a)) { ImGui::TextDisabled("%s", a.engine.running() ? tr("starting") : tr("stopped")); return; }
    switch (S.view) { case 0: networksView(a); break; case 1: devicesView(a); break; case 2: channelsView(a); break; default: framesView(a); break; }
}

void list(App& a) {
    if (!live(a)) { ImGui::TextDisabled("%s", a.engine.running() ? tr("starting") : tr("stopped")); return; }
    const auto& v = a.rx.whart.log;
    int n = 0;
    for (const auto& f : v) {
        if (n++ >= 200) break;
        ImGui::PushFont(a.mono, 0); ImGui::TextDisabled("%s", dect2::timefmt::clock(f.wallTime).c_str()); ImGui::PopFont(); ImGui::SameLine();
        ImGui::PushTextWrapPos(0); ImGui::TextUnformatted(f.info.c_str()); ImGui::PopTextWrapPos();
    }
    if (v.empty()) ImGui::TextDisabled("%s", tr("nothing heard yet"));
}

void receiver(App& a) {
    if (!live(a)) { ImGui::TextDisabled("%s", a.engine.running() ? tr("starting") : tr("stopped")); return; }
    const dect2::WhartTelemetry& t = a.rx.whart;
    auto kv = [&](const char* k, const char* fmt, auto... x) { ImGui::TextDisabled("%s", k); kvColumn(130 * gUi); ImGui::PushFont(a.mono, 0); ImGui::PushTextWrapPos(0); ImGui::Text(fmt, x...); ImGui::PopTextWrapPos(); ImGui::PopFont(); };
    kv(tr("state"), "%s", dect2::whartSummary(t).c_str());
    kv(tr("input"), "%.3f Msps, %.1f dBFS", t.inputRate / 1e6, t.levelDb);
    kv(tr("channels in window"), "%s", channels(t.channelMask).c_str());
    kv(tr("other 802.15.4"), "%llu", (unsigned long long)t.blocksBad);
    kv(tr("signal time"), "%.1f s", t.timeSec);
}

void status(App& a) {
    const bool run = a.engine.running(), on = live(a);
    const SignalStats& st = a.spec.stats;
    const AdcStatus adc = classifyAdc(st.rmsDbfs, st.peak, st.clipFraction);
    StatusPanel panel;
    lamp("IQ", run ? (adc == AdcStatus::Overload ? 3 : (adc == AdcStatus::Good ? 1 : 2)) : 0, (int)Ic::Wave); flowNext(12 * gUi);
    lamp(tr("Frames"), !on ? 0 : a.rx.whart.dataValid ? 1 : 0); flowNext(10 * gUi);
    ImGui::TextDisabled("|"); flowNext(10 * gUi);
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", tr("State")); ImGui::SameLine(0, 5 * gUi);
    ImGui::PushFont(a.mono, 0); ImGui::TextUnformatted(!on ? (run ? tr("starting") : tr("stopped")) : dect2::whartSummary(a.rx.whart).c_str()); ImGui::PopFont();
}

void summary(const App& a, std::string& l1, std::string& l2) {
    l1 = "WirelessHART";
    if (live(a)) l2 = dect2::whartSummary(a.rx.whart);
}

} // namespace

extern const ModeUi kWhartUi;
const ModeUi kWhartUi = {.sideTitle = "FRAMES", .tabName = "WirelessHART", .tabIcon = Ic::Radio, .tab = tab, .receiver = receiver, .list = list, .status = status, .summary = summary};
