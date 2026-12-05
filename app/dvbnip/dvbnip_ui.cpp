// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// DVB-NIP screens (receive only): the satellite lock lamps, the announcement documents (network and service information, service lists),
// the files that arrive with a Save button, and the multicast sessions. The carrier controls are the DVB-S ones: symbol rate, Auto.
#include "app.h"
#include "gfx/gfx.h"
#include "i18n/i18n.h"
#include "dect2/dvbnip/dvbnip_rx.h"
#include "dect2/dvbnip/dvbnip_tel.h"
#include "dect2/dvbs/dvbs_rx.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

namespace {

struct State {
    bool loaded = false, wasRunning = false;
    double srMsym = 0;                  // manual symbol rate in Msym/s, 0 = find it from the spectrum
    double pushedSr = -1;
    int view = 0;
    std::string note;                   // result of the last Save
};
State S;

bool live(const App& a) { return a.rx.standard == 905; }   // the engine reports its standard code (906) minus one

void loadState() {
    if (S.loaded) return;
    S.loaded = true;
    S.srMsym = std::max(0.0, plat::prefs().getD("dvbnipSr", 0.0));
}

void saveState(App& a) {
    plat::prefs().setD("dvbnipSr", S.srMsym);
    savePrefs(a);
}

std::string size(uint64_t b) {
    char s[32];
    if (b >= 1048576) snprintf(s, sizeof s, "%.1f MB", b / 1048576.0);
    else if (b >= 1024) snprintf(s, sizeof s, "%.1f kB", b / 1024.0);
    else snprintf(s, sizeof s, "%llu B", (unsigned long long)b);
    return s;
}

void tick(App& a) {
    loadState();
    const bool run = a.engine.running();
    if (run && (!S.wasRunning || S.pushedSr != S.srMsym)) {
        a.engine.dvbnip().setSymbolRate(S.srMsym * 1e6);
        S.pushedSr = S.srMsym;
    }
    S.wasRunning = run;
}

void notRunning(const App& a) { ImGui::TextDisabled("%s", a.engine.running() ? tr("starting") : tr("stopped")); }

// ---------------------------------------------------------------------------------------------- the views

void infoView(App& a) {
    const dect2::DvbNipTelemetry& t = a.rx.dvbnip;
    if (!t.announcement) { ImGui::TextDisabled("%s", tr("Looking for the announcement channel. It can take a few seconds once the carrier is locked.")); return; }
    ImGui::TextDisabled("%s: %s", tr("Announcement channel from"), t.announceSource.c_str());
    if (t.streamChanges) ImGui::TextDisabled("%s: %llu", tr("Times the stream changed"), (unsigned long long)t.streamChanges);
    ImGui::Spacing();
    if (t.haveNif && ImGui::CollapsingHeader(trw("Network information"), ImGuiTreeNodeFlags_DefaultOpen)) {
        for (const auto& n : t.nif.networks) {
            ImGui::Text("%s%s", n.name.empty() ? tr("(unnamed network)") : n.name.c_str(), n.actual ? "  (this one)" : "");
            if (n.hasPosition) { ImGui::SameLine(); ImGui::TextDisabled("%.1f deg", n.orbitalPosition); }
            for (const auto& s : n.streams) {
                ImGui::BulletText("%s  %s  %.3f MHz  %s  %s  %.3f Msym/s", s.providerName.c_str(), s.linkLayer.c_str(), s.frequencyKHz / 1e3, s.polarization.c_str(),
                                  s.modulation.c_str(), s.symbolRateKs / 1e3);
            }
        }
    }
    if (t.haveSif && ImGui::CollapsingHeader(trw("Service information"), ImGuiTreeNodeFlags_DefaultOpen)) {
        for (const auto& s : t.sif.streams)
            for (const auto& u : s.uris) ImGui::BulletText("%s", u.c_str());
    }
    for (const auto& l : t.serviceLists) {
        char h[200]; snprintf(h, sizeof h, "%s: %s##sl%p", tr("Services"), l.name.c_str(), (const void*)&l);
        if (!ImGui::CollapsingHeader(h, ImGuiTreeNodeFlags_DefaultOpen)) continue;
        for (const auto& s : l.services) {
            ImGui::BulletText("%s", s.name.empty() ? s.uniqueId.c_str() : s.name.c_str());
            if (!s.provider.empty()) { ImGui::SameLine(); ImGui::TextDisabled("%s", s.provider.c_str()); }
        }
    }
}

void filesView(App& a) {
    const dect2::DvbNipTelemetry& t = a.rx.dvbnip;
    if (!S.note.empty()) ImGui::TextDisabled("%s", S.note.c_str());
    if (!ImGui::BeginTable("##nipf", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_BordersInnerV, ImVec2(0, ImGui::GetContentRegionAvail().y))) return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn(tr("File"), ImGuiTableColumnFlags_WidthStretch); ImGui::TableSetupColumn(tr("Kind")); ImGui::TableSetupColumn(tr("Size"));
    ImGui::TableSetupColumn(tr("Progress")); ImGui::TableSetupColumn("");
    ImGui::TableHeadersRow();
    int row = 0;
    for (const auto& f : t.files) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::PushTextWrapPos(0); ImGui::TextUnformatted(f.location.empty() ? tr("(not named yet)") : f.location.c_str()); ImGui::PopTextWrapPos();
        ImGui::TableNextColumn(); ImGui::TextDisabled("%s", f.kind.c_str());
        ImGui::TableNextColumn(); ImGui::TextDisabled("%s", f.length ? size(f.length).c_str() : "-");
        ImGui::TableNextColumn();
        if (f.complete) {
            ImGui::TextUnformatted(f.md5 == 0 ? tr("complete, checksum wrong") : tr("complete"));
        } else if (f.symbolsTotal) {
            ImGui::ProgressBar((float)f.symbolsHave / (float)f.symbolsTotal, ImVec2(90 * gUi, 0));
        } else ImGui::TextDisabled("%s", tr("receiving"));
        ImGui::TableNextColumn();
        if (f.complete && !f.location.empty()) {
            char id[40]; snprintf(id, sizeof id, "%s##nipsave%d", tr("Save"), row);
            if (ImGui::SmallButton(id)) {
                std::string name = f.location;
                const size_t sl = name.find_last_of('/');
                if (sl != std::string::npos) name = name.substr(sl + 1);
                if (name.empty()) name = "file";
                std::vector<uint8_t> data;
                if (a.engine.dvbnip().fileData(f.location, data)) {
                    const std::string path = plat::saveFileDialog(name.c_str());
                    if (!path.empty()) {
                        std::ofstream o(path, std::ios::binary);
                        o.write((const char*)data.data(), (std::streamsize)data.size());
                        S.note = o ? std::string(tr("Saved")) + ": " + path : std::string(tr("Could not write")) + ": " + path;
                    }
                } else S.note = tr("The file is no longer held by the receiver");
            }
        }
        row++;
    }
    ImGui::EndTable();
    if (t.files.empty()) ImGui::TextDisabled("%s", tr("no file yet"));
}

void sessionsView(App& a) {
    const dect2::DvbNipTelemetry& t = a.rx.dvbnip;
    if (!ImGui::BeginTable("##nips", 6, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_BordersInnerV, ImVec2(0, ImGui::GetContentRegionAvail().y))) return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn(tr("Session"), ImGuiTableColumnFlags_WidthStretch); ImGui::TableSetupColumn(tr("Type")); ImGui::TableSetupColumn(tr("Address"));
    ImGui::TableSetupColumn(tr("Packets")); ImGui::TableSetupColumn(tr("Files")); ImGui::TableSetupColumn(tr("Data"));
    ImGui::TableHeadersRow();
    for (const auto& s : t.sessions) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn(); ImGui::TextUnformatted(s.announcement ? tr("Announcement channel") : s.name.c_str());
        ImGui::TableNextColumn(); ImGui::TextDisabled("%s", s.protocol.c_str());
        ImGui::TableNextColumn(); ImGui::TextDisabled("%s:%d", s.group.c_str(), s.port);
        ImGui::TableNextColumn(); ImGui::Text("%llu", (unsigned long long)s.packets);
        ImGui::TableNextColumn(); ImGui::Text("%llu / %llu", (unsigned long long)s.filesComplete, (unsigned long long)s.files);
        ImGui::TableNextColumn(); ImGui::Text("%s", size(s.bytes).c_str());
    }
    ImGui::EndTable();
    if (t.sessions.empty()) ImGui::TextDisabled("%s", tr("no session yet"));
    if (t.haveGateway) {
        for (const auto& g : t.gateway.sessions)
            if (g.protocol == "ROUTE") { ImGui::TextDisabled("%s", tr("Some sessions use ROUTE. OnAir SDR lists them but does not receive them yet.")); break; }
    }
}

void tab(App& a) {
    loadState();
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", tr("DVB-NIP: internet data sent over a DVB-S2 satellite carrier. Set the carrier in the tuning bar."));
    ImGui::Spacing();
    subNav("nipv", S.view, {"Information", "Files", "Sessions"});
    if (!live(a)) { notRunning(a); return; }
    if (S.view == 0) infoView(a); else if (S.view == 1) filesView(a); else sessionsView(a);
}

void list(App& a) {
    if (!live(a)) { notRunning(a); return; }
    const dect2::DvbNipTelemetry& t = a.rx.dvbnip;
    for (const auto& l : t.serviceLists)
        for (const auto& s : l.services) ImGui::TextUnformatted(s.name.empty() ? s.uniqueId.c_str() : s.name.c_str());
    if (!t.serviceCount) ImGui::TextDisabled("%s", tr("no services yet"));
}

void receiver(App& a) {
    if (!live(a)) { notRunning(a); return; }
    const dect2::DvbNipTelemetry& t = a.rx.dvbnip;
    auto kv = [&](const char* k, const char* fmt, auto... x) { ImGui::TextDisabled("%s", k); kvColumn(130 * gUi); ImGui::PushFont(a.mono, 0); ImGui::PushTextWrapPos(0); ImGui::Text(fmt, x...); ImGui::PopTextWrapPos(); ImGui::PopFont(); };
    kv(tr("state"), "%s", dect2::dvbnipSummary(t).c_str());
    kv(tr("symbol rate"), "%.3f Msym/s", t.phy.symbolRate / 1e6);
    kv(tr("Es/N0"), "%.1f dB", t.snrDb);
    kv(tr("frames"), "%llu ok, %llu bad", (unsigned long long)t.blocksOk, (unsigned long long)t.blocksBad);
    kv(tr("GSE frames"), "%llu", (unsigned long long)t.gseFrames);
    kv(tr("IP packets"), "%llu", (unsigned long long)t.ipPackets);
    kv(tr("UDP datagrams"), "%llu", (unsigned long long)t.udpDatagrams);
}

void status(App& a) {
    const bool run = a.engine.running(), on = live(a);
    const SignalStats& st = a.spec.stats;
    const AdcStatus adc = classifyAdc(st.rmsDbfs, st.peak, st.clipFraction);
    StatusPanel panel;
    lamp("IQ", run ? (adc == AdcStatus::Overload ? 3 : (adc == AdcStatus::Good ? 1 : 2)) : 0, (int)Ic::Wave); flowNext(12 * gUi);
    dvbsStatusRows(a, a.rx.dvbnip.phy, on, run);
    flowNext(12 * gUi);
    lamp(tr("Announcement"), !on ? 0 : a.rx.dvbnip.announcement ? 1 : 0);
}

void summary(const App& a, std::string& l1, std::string& l2) {
    l1 = "DVB-NIP";
    if (live(a)) l2 = dect2::dvbnipSummary(a.rx.dvbnip);
}

// The DVB-S carrier controls: symbol rate by hand or from the spectrum
void tuner(App& a, bool& retune) {
    (void)retune;   // handed to the running receiver, no retune needed
    loadState();
    const double fs = a.engine.running() ? a.engine.sampleRate() : dect2::dvbsTuning().sampleRate;
    const double maxMsym = std::floor(dect2::dvbsMaxSymbolRate(fs) / 1e3) / 1e3;
    bool ch = false;
    ImGui::TextDisabled("%s", tr("Symbol rate"));
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", tr("Auto measures the width of the carrier in the spectrum. Set it by hand for weak or narrow carriers."));
    sameLineIf(ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::CalcTextSize("Auto").x, 6 * gUi);
    bool autoSr = S.srMsym <= 0;
    if (ImGui::Checkbox("Auto##nipsr", &autoSr)) {
        if (autoSr) S.srMsym = 0;
        else S.srMsym = live(a) && a.rx.dvbnip.phy.symbolRate > 0 ? std::round(a.rx.dvbnip.phy.symbolRate / 1e3) / 1e3 : 5.0;
        ch = true;
    }
    sameLineIf(104 * gUi, 6 * gUi);
    ImGui::BeginDisabled(autoSr);
    ImGui::SetNextItemWidth(std::min(104 * gUi, ImGui::GetContentRegionAvail().x));
    double v = autoSr ? (live(a) ? a.rx.dvbnip.phy.symbolRate / 1e6 : 0.0) : S.srMsym;
    if (ImGui::InputDouble("##nipsrv", &v, 0, 0, "%.3f Msym/s") && !autoSr) {
        S.srMsym = std::max(dect2::dvbsMinSymbolRate() / 1e6, std::min(maxMsym, v));
        ch = true;
    }
    ImGui::EndDisabled();
    if (ch) saveState(a);
}

} // namespace

extern const ModeUi kDvbNipUi;
const ModeUi kDvbNipUi = {.sideTitle = "SERVICES", .tabName = "DVB-NIP", .tabIcon = Ic::Tv, .tab = tab, .receiver = receiver, .list = list, .status = status, .summary = summary, .tuner = tuner, .tick = tick};
