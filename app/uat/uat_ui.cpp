// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// UAT (978 MHz): aircraft table, FIS-B weather text, message log.
#include "../panels/photo_links_ui.h"
#include "../adsb/adsb_map.h"
#include "../state/recdir.h"
#include "../ui/typography.h"
#include "app.h"
#include "dect2/uat/uat_rx.h"
#include "dect2/uat/uat_tel.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>

namespace {

struct State {
    bool loaded = false;
    double refLat = 39.0, refLon = -77.0;
    uint32_t sel = 0xFFFFFFFFu;
    adsbmap::View map;
    bool mapInit = false;
    bool saveRaw = false;
    std::string rawPath;
};
State S;

bool live(const App& a) { return a.rx.standard == 84; }

std::string rawFile();   // below: the raw messages file of today

void loadState() {
    if (S.loaded) return;
    S.loaded = true;
    plat::Prefs& d = plat::prefs();
    if (d.has("uatLat")) S.refLat = d.getD("uatLat", S.refLat);
    if (d.has("uatLon")) S.refLon = d.getD("uatLon", S.refLon);
    S.saveRaw = d.getB("uatSaveRaw", false);
    S.rawPath = rawFile();
    S.map.lat = S.refLat; S.map.lon = S.refLon; S.map.zoom = 7;
}

void setRef(App& a, double la, double lo) {
    S.refLat = std::max(-90.0, std::min(90.0, la));
    S.refLon = std::max(-180.0, std::min(180.0, lo));
    plat::prefs().setD("uatLat", S.refLat); plat::prefs().setD("uatLon", S.refLon);
    savePrefs(a);
}

void tick(App& a) {
    loadState();
    if (live(a)) a.engine.uat().setReference(S.refLat, S.refLon);
    a.engine.uat().setRawLog(S.saveRaw && live(a) ? S.rawPath : std::string());
}

void tuner(App& a, bool&) {
    double la = S.refLat, lo = S.refLon;
    ImGui::SetNextItemWidth(110 * gUi);
    bool ch = ImGui::InputDouble("##uatlat", &la, 0, 0, "%.4f N");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(110 * gUi);
    ch |= ImGui::InputDouble("##uatlon", &lo, 0, 0, "%.4f E");
    if (ch) setRef(a, la, lo);
}

void aircraftTable(const dect2::UatTelemetry& t) {
    if (ImGui::BeginTable("##uata", 8, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV, ImVec2(0, 0))) {
        ImGui::TableSetupColumn("ICAO"); ImGui::TableSetupColumn("Call"); ImGui::TableSetupColumn("Alt ft");
        ImGui::TableSetupColumn("Speed"); ImGui::TableSetupColumn("Hdg"); ImGui::TableSetupColumn("Range");
        ImGui::TableSetupColumn("Src"); ImGui::TableSetupColumn("Age");
        ImGui::TableHeadersRow();
        for (const auto& ac : t.aircraft) {
            ImGui::TableNextRow();
            char id[16]; snprintf(id, sizeof id, "%06X", ac.icao & 0xFFFFFF);
            ImGui::TableNextColumn();
            if (ImGui::Selectable(id, S.sel == ac.icao, ImGuiSelectableFlags_SpanAllColumns)) S.sel = S.sel == ac.icao ? 0xFFFFFFFFu : ac.icao;
            if (ImGui::BeginPopupContextItem()) { photolinks::aircraftMenuItems(ac.icao & 0xFFFFFF, "", ac.callsign); ImGui::EndPopup(); }
            ImGui::TableNextColumn(); ImGui::TextUnformatted(ac.callsign.empty() ? "-" : ac.callsign.c_str());
            ImGui::TableNextColumn(); ImGui::Text(ac.hasAlt ? "%d" : "-", ac.altFt);
            ImGui::TableNextColumn(); ImGui::Text(ac.hasSpeed ? "%d kt" : "-", ac.speedKt);
            ImGui::TableNextColumn(); ImGui::Text(ac.hasHeading ? "%.0f" : "-", ac.headingDeg);
            ImGui::TableNextColumn(); ImGui::Text(ac.hasRange ? "%.1f NM" : "-", ac.distNm);
            ImGui::TableNextColumn(); ImGui::TextUnformatted(ac.tisb ? "TIS-B" : "ADS-B");
            ImGui::TableNextColumn(); ImGui::Text("%.0f s", ac.ageSec);
        }
        ImGui::EndTable();
    }
}

ImU32 overlayCol() { const unsigned c = adsbmap::overlayText(); return 0xFF000000u | ((c & 255) << 16) | (c & 0xFF00) | ((c >> 16) & 255); }

// One text file per day in the recordings folder, one line per decoded frame (dump978 raw format).
std::string rawFile() {
    char b[48];
    const std::time_t t = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    strftime(b, sizeof b, "uat-raw-%Y-%m-%d.txt", &tm);
    return recordingsSub("uat") + "/" + b;
}

void aircraftMap(const dect2::UatTelemetry& t) {
    const ImVec2 size(ImGui::GetContentRegionAvail().x, std::max(120.f, ImGui::GetContentRegionAvail().y - 4 * gUi));
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    adsbmap::draw(S.map, size);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(p0, ImVec2(p0.x + size.x, p0.y + size.y), true);
    ImVec2 click;
    const bool clicked = adsbmap::clickedAt(click);
    float bestD = 14 * gUi;
    int placed = 0;
    for (const auto& ac : t.aircraft) {
        if (!ac.hasPos) continue;
        placed++;
        const ImVec2 q = adsbmap::project(ac.lat, ac.lon);
        const bool sel = S.sel == ac.icao;
        const ImU32 col = adsbmap::acColour(adsbmap::AcSrc::Adsb, ac.ageSec);
        if (ac.track.size() > 1) {
            ImVec2 prev = adsbmap::project(ac.track[0].first, ac.track[0].second);
            for (size_t i = 1; i < ac.track.size(); i++) { const ImVec2 p = adsbmap::project(ac.track[i].first, ac.track[i].second); dl->AddLine(prev, p, (col & 0x00FFFFFF) | 0x90000000, 1.5f); prev = p; }
        }
        const float r = (sel ? 13.f : 11.f) * gUi, ang = (ac.hasHeading ? ac.headingDeg : 0.f) * 3.14159265f / 180.f, ch = std::cos(ang), sh = std::sin(ang);
        auto gv = [&](float x, float y) { return ImVec2(q.x + (x * ch - y * sh) * r, q.y + (x * sh + y * ch) * r); };
        ImVec2 g[12] = { gv(0, -1), gv(0.08f, -0.2f), gv(1.15f, 0.05f), gv(1.15f, 0.18f), gv(0.08f, 0.08f), gv(0.07f, 0.55f),
                         gv(-0.07f, 0.55f), gv(-0.08f, 0.08f), gv(-1.15f, 0.18f), gv(-1.15f, 0.05f), gv(-0.08f, -0.2f), gv(0, -1) };
        dl->AddConcavePolyFilled(g, 12, col);
        dl->AddPolyline(g, 12, overlayCol(), ImDrawFlags_Closed, sel ? 1.6f : 1.f);
        char b[96];
        if (ac.hasAlt) snprintf(b, sizeof b, "%s %s  %d ft", ac.callsign.empty() ? "" : ac.callsign.c_str(), ac.tisb ? "TIS-B" : "UAT", ac.altFt);
        else snprintf(b, sizeof b, "%06X %s", ac.icao & 0xFFFFFF, ac.callsign.c_str());
        if (adsbmap::labelsAt(S.map.zoom, sel)) dl->AddText(ImVec2(q.x + 9 * gUi, q.y - 7 * gUi), overlayCol(), b);
        if (clicked) { const float dd = std::hypot(click.x - q.x, click.y - q.y); if (dd < bestD) { bestD = dd; S.sel = ac.icao; } }
    }
    dl->PopClipRect();
    adsbmap::legend(size.x, "%d of %zu UAT aircraft placed", placed, t.aircraft.size());
}

void tab(App& a) {
    const dect2::UatTelemetry& t = a.rx.uat;
    if (!live(a)) { ImGui::TextDisabled("%s", a.engine.running() ? tr("starting") : tr("Start the receiver.")); }
    else if (t.aircraft.empty() && t.fisb.empty()) { ImGui::PushTextWrapPos(0); ImGui::TextDisabled("%s", tr("No UAT message yet. UAT is on 978 MHz and is used in the United States; aircraft and FIS-B ground stations appear here as they are heard.")); ImGui::PopTextWrapPos(); }
    // Its own tab bar: the items used to land in the main tab bar of the window (Overview, UAT, Receiver ...), where clicks did nothing
    if (!ImGui::BeginTabBar("uat_views")) return;
    if (typo::beginTabItem(tr("Map"))) {
        adsbmap::tileControls("never the position itself");
        if (ImGui::Checkbox(tr("Save raw messages"), &S.saveRaw)) { S.rawPath = rawFile(); plat::prefs().setB("uatSaveRaw", S.saveRaw); }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Append every decoded UAT frame, one line each (-hex; downlink, +hex; uplink, rs=N; for corrected bytes), to a file in the recordings folder, uat/uat-raw-<date>.txt."));
        if (S.saveRaw) { ImGui::SameLine(); ImGui::TextDisabled("%s", rawFile().c_str()); }
        aircraftMap(t);
        ImGui::EndTabItem();
    }
    if (typo::beginTabItem("Aircraft")) { aircraftTable(t); ImGui::EndTabItem(); }
    if (typo::beginTabItem("FIS-B")) {
        for (const auto& p : t.fisb) {
            ImGui::TextDisabled("%s", p.title.c_str());
            ImGui::PushTextWrapPos(0);
            ImGui::TextUnformatted(p.text.empty() ? "(no text)" : p.text.c_str());
            ImGui::PopTextWrapPos();
            ImGui::Separator();
        }
        ImGui::EndTabItem();
    }
    if (typo::beginTabItem(tr("Radar"))) {
        // FIS-B NEXRAD: the bins with an echo, plotted on latitude and longitude
        const auto& c = t.nexrad;
        if (c.empty()) ImGui::TextDisabled("%s", tr("No weather radar blocks received yet (FIS-B products 63 and 64, US ground stations)."));
        else {
            float laMin = 90, laMax = -90, loMin = 360, loMax = -360;
            for (const auto& k : c) { laMin = std::min(laMin, k.lat - k.dLat); laMax = std::max(laMax, k.lat); loMin = std::min(loMin, k.lon); loMax = std::max(loMax, k.lon + k.dLon); }
            const float w = ImGui::GetContentRegionAvail().x, h = std::max(160.f, ImGui::GetContentRegionAvail().y - 24.f);
            ImVec2 p = ImGui::GetCursorScreenPos();
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const float sx = w / std::max(0.01f, loMax - loMin), sy = h / std::max(0.01f, laMax - laMin);
            static const ImU32 lev[8] = {0, 0xFF1F7F1F, 0xFF20C030, 0xFF20E0E0, 0xFF2090FF, 0xFF2040FF, 0xFF4020C0, 0xFFD040D0};
            for (const auto& k : c) {
                const float x0 = p.x + (k.lon - loMin) * sx, y0 = p.y + (laMax - k.lat) * sy;
                dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x0 + std::max(1.f, k.dLon * sx), y0 + std::max(1.f, k.dLat * sy)), lev[k.value & 7]);
            }
            ImGui::Dummy(ImVec2(w, h));
            ImGui::TextDisabled("%s: %.2f to %.2f, %s: %.2f to %.2f (%s)", tr("latitude"), laMin, laMax, tr("longitude"), loMin > 180 ? loMin - 360 : loMin, loMax > 180 ? loMax - 360 : loMax, tr("levels 2 to 7, last 15 minutes"));
        }
        ImGui::EndTabItem();
    }
    if (typo::beginTabItem("Log")) {
        for (auto it = t.framesLog.rbegin(); it != t.framesLog.rend(); ++it) {
            ImGui::TextDisabled("%.1f  %s", it->timeSec, it->kind.c_str());
            ImGui::TextWrapped("%s", it->summary.c_str());
        }
        ImGui::EndTabItem();
    }
    ImGui::EndTabBar();
}

void receiver(App& a) {   // the Receiver tab: the receiver's own state; the aircraft, FIS-B, radar and log views are on the UAT tab
    const dect2::UatTelemetry& t = a.rx.uat;
    if (!live(a)) { ImGui::TextDisabled("%s", a.engine.running() ? tr("starting") : tr("stopped")); return; }
    ImGui::PushFont(a.mono, 0);
    ImGui::TextUnformatted(dect2::uatSummary(t).c_str());
    ImGui::PopFont();
}

void list(App& a) {
    for (const auto& ac : a.rx.uat.aircraft) {
        char b[48]; snprintf(b, sizeof b, "%06X %s", ac.icao & 0xFFFFFF, ac.callsign.empty() ? "" : ac.callsign.c_str());
        ImGui::Selectable(b, S.sel == ac.icao);
    }
}

void status(App& a) {
    const bool on = live(a);
    lamp("Data", !on ? 0 : a.rx.uat.dataValid ? 1 : 2);
    flowNext(10 * gUi);
    ImGui::TextDisabled("|"); flowNext(10 * gUi);
    ImGui::PushFont(a.mono, 0);
    ImGui::TextUnformatted(on ? dect2::uatSummary(a.rx.uat).c_str() : "stopped");
    ImGui::PopFont();
    flowEnd();
}

void summary(const App& a, std::string& l1, std::string& l2) {
    l1 = "UAT 978 MHz";
    l2 = live(a) ? dect2::uatSummary(a.rx.uat) : "";
}

void synth(App& a, bool& changed) {
    int n = a.tune.synth.modeOpt[0] > 0 ? a.tune.synth.modeOpt[0] : 4;
    if (ImGui::SliderInt("Aircraft", &n, 1, 12)) { a.tune.synth.modeOpt[0] = n; changed = true; }
}

} // namespace

extern const ModeUi kUatUi;
const ModeUi kUatUi = {
    .sideTitle = "AIRCRAFT",
    .tabName = "UAT",
    .tabIcon = Ic::Compass,
    .tab = tab,
    .receiver = receiver,
    .list = list,
    .status = status,
    .summary = summary,
    .tuner = tuner,
    .synth = synth,
    .tick = tick,
};
