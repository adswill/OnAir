// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Screens of the satellite carrier and burst detector modes (core/src/satmisc). One screen, driven by the system table: it says plainly what each
// system is and what is not known about it. Elements come from the same folder as the tracker's.
#include "app.h"
#include "dect2/satmisc/sat_elements.h"
#include "dect2/satmisc/satdetect_live.h"
#include "dect2/satmisc/sat_hours.h"
#include "dect2/satmisc/satdetect_tel.h"
#include "state/results_export.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <future>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

// the elements for this screen and the meteor scatter one (declared there)
namespace satui {

struct Elements {
    std::mutex mu;
    std::vector<dect2::Tle> tles;
    uint64_t version = 0;
    double loadedAt = -1e9;
    std::future<void> job;
};
Elements gE;

// Every frame: reload from the tracker's folder at most every ten minutes, in the background
void elementsTick(std::vector<dect2::Tle>& out, uint64_t& seenVersion) {
    const double now = ImGui::GetTime();
    if (now - gE.loadedAt > 600 && (!gE.job.valid() || gE.job.wait_for(std::chrono::seconds(0)) == std::future_status::ready)) {
        gE.loadedAt = now;
        const std::string dir = plat::dataDir() + "/tle";
        gE.job = std::async(std::launch::async, [dir] {
            std::vector<dect2::Tle> v = dect2::satmisc::loadAllElements(dir);
            std::lock_guard<std::mutex> k(gE.mu);
            gE.tles = std::move(v); gE.version++;
        });
    }
    std::lock_guard<std::mutex> k(gE.mu);
    if (seenVersion != gE.version) { out = gE.tles; seenVersion = gE.version; }
}

} // namespace satui

namespace {

struct State {
    std::vector<dect2::Tle> tles;
    uint64_t seen = 0, pushed = 0;
    double lastHop = 0, lastActive = 0;
    bool hop = true;
    dect2::satmisc::HourProfile hours;   // hour-of-day activity of each channel, kept in satcom-hours.txt
    bool hoursLoaded = false;
    double hourTick = 0, hourSave = 0;
};
State S;

bool live(const App& a) { return a.rx.standard == a.family + 1; }
const dect2::satmisc::SatSystem* sys(const App& a) { return dect2::satmisc::satSystem(a.family + 2); }
constexpr int kIssFamily = 562;

void pushElements(App& a) {
    const auto* s = sys(a);
    if (!s || !s->tleMatch) return;
    satui::elementsTick(S.tles, S.seen);
    if (S.seen != S.pushed && a.engine.running()) {
        double lat, lon;
        receiverLocation(lat, lon);
        a.engine.satdetect().setSatellites(S.tles, lat, lon, receiverAltitudeM() / 1000);
        S.pushed = S.seen;
    }
}

void openAs(App& a, int family, double mhz) {
    setFamily(a, family);
    a.freqMhz = mhz;
    if (a.engine.running()) { a.tune.centerHz = a.freqMhz * 1e6; a.engine.retune(a.tune); }
}

// the protocol an ISS channel hands to
int familyForChannel(const std::string& c) {
    if (c == "APRS packet") return 24;
    if (c == "FM voice / SSTV" || c == "Voice repeater" || c == "UHF simplex") return 41;
    return -1;
}

void linesView(App& a, const dect2::SatDetectTelemetry& t) {
    const bool issMode = a.family == kIssFamily;
    if (t.lines.empty()) { ImGui::TextDisabled("%s", tr("No carrier yet.")); return; }
    if (!ImGui::BeginTable("##sdlines", issMode ? 8 : 7, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_ScrollY)) return;
    ImGui::TableSetupColumn(tr("MHz")); ImGui::TableSetupColumn(tr("SNR")); ImGui::TableSetupColumn(tr("Drift Hz/s")); ImGui::TableSetupColumn(tr("Seconds"));
    ImGui::TableSetupColumn(tr("Channel")); ImGui::TableSetupColumn(tr("Satellite")); ImGui::TableSetupColumn(tr("Fit Hz"));
    if (issMode) ImGui::TableSetupColumn("##open");
    ImGui::TableHeadersRow();
    int row = 0;
    for (const auto& l : t.lines) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        if (l.mhz > 0) ImGui::Text("%.4f", l.mhz); else ImGui::Text("%+.0f Hz", l.offsetHz);
        if (l.active) { ImGui::SameLine(); ImGui::TextColored(ImVec4(0.5f, 0.9f, 0.5f, 1), "*"); }
        ImGui::TableNextColumn(); ImGui::Text("%.0f", l.snrDb);
        ImGui::TableNextColumn(); ImGui::Text("%+.1f", l.driftHzS);
        ImGui::TableNextColumn(); ImGui::Text("%.0f", l.durSec);
        ImGui::TableNextColumn(); ImGui::TextUnformatted(l.channel.c_str());
        ImGui::TableNextColumn();
        if (l.sat.empty()) ImGui::TextDisabled("-");
        else if (l.ambiguous) ImGui::Text("%s (%s)", l.sat.c_str(), tr("or a neighbour"));
        else ImGui::TextUnformatted(l.sat.c_str());
        ImGui::TableNextColumn();
        if (!l.sat.empty()) ImGui::Text("%.0f", l.rmsHz);
        if (issMode) {
            ImGui::TableNextColumn();
            const int f = familyForChannel(l.channel);
            if (f >= 0 && l.mhz > 0) {
                char lb[32]; snprintf(lb, sizeof lb, "%s##o%d", f == 24 ? tr("Decode") : tr("Listen"), row);
                if (ImGui::SmallButton(lb)) { openAs(a, f, f == 24 ? 145.825 : std::round(l.mhz * 1000) / 1000); ImGui::EndTable(); return; }
            }
        }
        row++;
    }
    ImGui::EndTable();
    {
        static std::string note;
        resexp::Table x; x.cols = {"mhz", "offset_hz", "active", "snr_db", "drift_hz_s", "seconds", "channel", "satellite", "ambiguous", "fit_hz"};
        for (const auto& l : t.lines)
            x.add({l.mhz > 0 ? resexp::num(l.mhz, 4) : "", resexp::num(l.offsetHz, 0), l.active ? "1" : "0", resexp::num(l.snrDb, 0), resexp::num(l.driftHzS, 1),
                   resexp::num(l.durSec, 0), l.channel, l.sat, l.ambiguous ? "1" : "0", l.sat.empty() ? "" : resexp::num(l.rmsHz, 0)});
        resexp::saveButton(x, "satcom_carriers", note, "svsdl");
        if (!note.empty()) { ImGui::SameLine(); ImGui::TextDisabled("%s", note.c_str()); }
    }
}

std::filesystem::path hoursFile() { return std::filesystem::path(reinterpret_cast<const char8_t*>((plat::dataDir() + "/satcom-hours.txt").c_str())); }

void loadHours() {
    S.hoursLoaded = true;
    std::ifstream f(hoursFile(), std::ios::binary);
    if (!f) return;
    std::stringstream ss; ss << f.rdbuf();
    S.hours.parse(ss.str());
}

void saveHours() {
    std::error_code ec;
    std::filesystem::create_directories(hoursFile().parent_path(), ec);
    const std::filesystem::path tmp = hoursFile().string() + ".tmp";
    { std::ofstream o(tmp, std::ios::binary | std::ios::trunc); o << S.hours.serialize(); if (!o) return; }
    std::filesystem::rename(tmp, hoursFile(), ec);
    S.hours.clearDirty();
}

// the channel's name in the profile: the system and the channel, so two systems' channels stay apart; "" when it has neither a name nor a frequency
std::string hourKey(const App& a, const dect2::SdChan& c) {
    if (c.channel.empty() && c.mhz <= 0) return "";
    const auto* s = sys(a);
    char b[32]; snprintf(b, sizeof b, "%.3f MHz", c.mhz);
    return std::string(s ? s->name : "") + " | " + (c.channel.empty() ? std::string(b) : c.channel);
}

// Every frame on this screen: each active channel gets the time since the last frame, in the local hour now. A gap of more than 2 s (window hidden) counts 2 s.
void recordHours(App& a) {
    if (!S.hoursLoaded) loadHours();
    const double now = ImGui::GetTime();
    const double dt = S.hourTick > 0 ? std::min(now - S.hourTick, 2.0) : 0;
    S.hourTick = now;
    if (dt > 0 && live(a) && a.engine.running()) {
        const std::time_t t = std::time(nullptr);
        const int hour = std::localtime(&t)->tm_hour;
        for (const auto& c : a.rx.satdetect.channels) if (c.active) S.hours.add(hourKey(a, c), hour, dt);
    }
    if (S.hours.dirty() && now - S.hourSave > 60) { S.hourSave = now; saveHours(); }
}

// a 24-bar strip, one bar per local hour, the channel's busiest hour at full height
void hourStrip(const dect2::satmisc::HourProfile::Bins& b) {
    const auto h = dect2::satmisc::HourProfile::bars(b);
    const float step = 3 * gUi, bw = 2 * gUi, hgt = ImGui::GetTextLineHeight();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(step * 24, hgt));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImU32 col = ImGui::GetColorU32(pal::accent());
    for (int i = 0; i < 24; i++) {
        const float bh = (float)h[(size_t)i] * hgt;
        if (bh <= 0) continue;
        dl->AddRectFilled(ImVec2(p.x + i * step, p.y + hgt - bh), ImVec2(p.x + i * step + bw, p.y + hgt), col);
    }
}

void channelsView(App& a, const dect2::SatDetectTelemetry& t) {
    if (t.channels.empty()) { ImGui::TextDisabled("%s", tr("No active channel yet.")); return; }
    if (!ImGui::BeginTable("##sdchan", 7, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_ScrollY)) return;
    ImGui::TableSetupColumn(tr("MHz")); ImGui::TableSetupColumn(tr("Width kHz")); ImGui::TableSetupColumn(tr("SNR")); ImGui::TableSetupColumn(tr("Duty %")); ImGui::TableSetupColumn(tr("Bursts")); ImGui::TableSetupColumn(tr("Channel"));
    ImGui::TableSetupColumn(tr("Hours"));
    ImGui::TableHeadersRow();
    for (const auto& c : t.channels) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        if (c.mhz > 0) ImGui::Text("%.3f", c.mhz); else ImGui::Text("%+.0f kHz", c.offsetHz / 1e3);
        if (c.active) { ImGui::SameLine(); ImGui::TextColored(ImVec4(0.5f, 0.9f, 0.5f, 1), "*"); }
        ImGui::TableNextColumn(); ImGui::Text("%.1f", c.widthHz / 1e3);
        ImGui::TableNextColumn(); ImGui::Text("%.0f", c.snrDb);
        ImGui::TableNextColumn(); ImGui::Text("%.0f", c.duty * 100);
        ImGui::TableNextColumn(); ImGui::Text("%u", c.bursts);
        ImGui::TableNextColumn(); ImGui::TextUnformatted(c.channel.c_str());
        ImGui::TableNextColumn();
        if (const auto* hb = S.hours.get(hourKey(a, c))) hourStrip(*hb);
    }
    ImGui::EndTable();
    ImGui::TextDisabled("(?)");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Hours: one bar per hour of the day (local time) for each channel: how long it was active then, summed over the days kept. The tallest bar is the busiest hour."));
    {
        static std::string note;
        resexp::Table x; x.cols = {"mhz", "width_khz", "snr_db", "duty_pct", "bursts", "channel", "active"};
        for (const auto& c : t.channels)
            x.add({c.mhz > 0 ? resexp::num(c.mhz, 3) : "", resexp::num(c.widthHz / 1e3, 1), resexp::num(c.snrDb, 0), resexp::num(c.duty * 100, 0),
                   std::to_string(c.bursts), c.channel, c.active ? "1" : "0"});
        resexp::saveButton(x, "satcom_channels", note, "svsdc");
        if (!note.empty()) { ImGui::SameLine(); ImGui::TextDisabled("%s", note.c_str()); }
    }
}

void framesView(const dect2::SatDetectTelemetry& t) {
    for (const auto& f : t.frames) {
        ImGui::TextColored(f.detected ? ImVec4(0.5f, 0.9f, 0.5f, 1) : ImVec4(0.7f, 0.7f, 0.7f, 1), "%s", f.detected ? tr("Detected") : tr("Not detected"));
        ImGui::Text("%s: %.3f Hz, %.1f dB over the background", tr("Repetition"), f.measuredHz, f.levelDb);
    }
}

void tab(App& a) {
    const auto* s = sys(a);
    if (!s) return;
    ImGui::PushTextWrapPos(0);
    ImGui::TextDisabled("%s", tr(s->note));
    ImGui::PopTextWrapPos();
    if (a.family == kIssFamily) {
        ImGui::Checkbox(tr("Change band by itself when nothing is heard"), &S.hop);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Goes between the VHF downlinks (145.800 and 145.825 in one view) and the UHF repeater every 20 seconds until a carrier is found."));
    }
    if (s->tleMatch && S.tles.empty()) ImGui::TextColored(pal::warnAmber(), "%s", tr("No orbital elements yet: open View > Passes once to download them."));
    if (!live(a)) { ImGui::TextDisabled("%s", a.engine.running() ? tr("starting") : tr("start the receiver")); return; }
    const dect2::SatDetectTelemetry& t = a.rx.satdetect;
    if (!t.spectrum.empty()) ImGui::PlotLines("##sdspec", t.spectrum.data(), (int)t.spectrum.size(), 0, nullptr, -3.f, 40.f, ImVec2(ImGui::GetContentRegionAvail().x, 60 * gUi));
    if (s->method == dect2::satmisc::SdMethod::Carrier) linesView(a, t);
    else if (s->method == dect2::satmisc::SdMethod::Channel) channelsView(a, t);
    else framesView(t);
}

void tick(App& a) {
    pushElements(a);
    recordHours(a);
    if (a.family != kIssFamily || !S.hop || !live(a) || !a.engine.running()) return;
    const double now = ImGui::GetTime();
    if (a.rx.satdetect.dataValid) S.lastActive = now;
    if (now - std::max(S.lastActive, S.lastHop) < 20) return;
    S.lastHop = now;
    a.freqMhz = dect2::satmisc::issNextCentreMhz(a.freqMhz);
    a.tune.centerHz = a.freqMhz * 1e6;
    a.engine.retune(a.tune);
}

void receiver(App& a) {
    if (!live(a)) { ImGui::TextDisabled("%s", a.engine.running() ? tr("starting") : tr("stopped")); return; }
    const auto& t = a.rx.satdetect;
    ImGui::TextUnformatted(dect2::sdSummary(t).c_str());
    ImGui::Text("%s: %.2f Msps, %.1f Hz", tr("Input"), t.inputRate / 1e6, t.binHz);
    if (sys(a) && sys(a)->tleMatch) ImGui::Text("%s: %d", tr("Satellites with elements"), t.catalog);
}

void status(App& a) {
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(!live(a) ? (a.engine.running() ? tr("starting") : tr("stopped")) : dect2::sdSummary(a.rx.satdetect).c_str());
}

void summary(const App& a, std::string& l1, std::string& l2) {
    const auto* s = sys(a);
    l1 = s ? s->name : "";
    if (live(a)) l2 = dect2::sdSummary(a.rx.satdetect);
}

void synth(App& a, bool& changed) {
    const char* names[] = {tr("Signal"), tr("Noise only")};
    int& o = a.tune.synth.modeOpt[0];
    if (o < 0 || o > 1) o = 0;
    for (int i = 0; i < 2; i++) { if (i) ImGui::SameLine(); if (ImGui::RadioButton(names[i], o == i)) { o = i; changed = true; } }
}

} // namespace

extern const ModeUi kSatDetectUi;
const ModeUi kSatDetectUi = {
    .sideTitle = "SIGNALS",
    .tabName = "Signals",
    .tabIcon = Ic::Signal,
    .tab = tab,
    .receiver = receiver,
    .status = status,
    .summary = summary,
    .synth = synth,
    .tick = tick,
};
