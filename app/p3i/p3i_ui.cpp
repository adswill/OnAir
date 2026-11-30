// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// PilotAware P3i screens: the aircraft table (ICAO address, altitude, speed, track, level, last heard, distance and bearing from the receiver) and the live map
// through the shared slippy map of ADS-B (adsb_map.h). Receive only. Positions are what the aircraft broadcast openly; P3i sends no vertical speed.
#include "app.h"
#include "../adsb/adsb_map.h"
#include "../panels/automation_internal.h"
#include "dect2/geo/maidenhead.h"
#include "dect2/p3i/p3i_prox.h"
#include "dect2/p3i/p3i_rx.h"
#include "dect2/p3i/p3i_tel.h"
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <string>

namespace {

struct State {
    bool loaded = false;
    double lat = 25.25, lon = 55.36;       // the receiver's position, shared with the ADS-B screen's setting
    bool haveRef = false;
    double pushedLat = 1e9, pushedLon = 1e9;
    uint32_t sel = 0xFFFFFFFFu;
    int view = 0;                          // 0 map, 1 table
    adsbmap::View map;
    char posText[64] = "";
    std::string msg;
    dect2::p3iprox::Spec prox;             // proximity alert (off by default; prefs p3iProxOn, p3iProxKm, p3iProxM)
    dect2::p3iprox::Watch proxWatch;
};
State S;

bool live(const App& a) { return a.rx.standard == 910; }   // the engine reports its standard code minus one (engine standard 911)

void loadState() {
    if (S.loaded) return;
    S.loaded = true;
    plat::Prefs& d = plat::prefs();
    if (d.has("adsbLat") && d.has("adsbLon")) { S.lat = d.getD("adsbLat", S.lat); S.lon = d.getD("adsbLon", S.lon); S.haveRef = true; }
    S.map.zoom = (int)d.getI("p3iZoom", 10);
    S.prox.on = d.getI("p3iProxOn", 0) != 0;
    S.prox.radiusKm = d.getD("p3iProxKm", 2.0);
    S.prox.bandM = d.getD("p3iProxM", 300.0);
    S.map.lat = S.lat; S.map.lon = S.lon;
    snprintf(S.posText, sizeof S.posText, "%.5f, %.5f", S.lat, S.lon);
}

void kvRow(const App& a, const char* k, const char* fmt, ...) {
    ImGui::TextDisabled("%s", tr(k)); kvColumn(130 * gUi);
    char b[512];
    va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
    ImGui::PushFont(a.mono, 0); ImGui::PushTextWrapPos(0); ImGui::TextUnformatted(b); ImGui::PopTextWrapPos(); ImGui::PopFont();
}

std::string idText(uint32_t i) { char b[12]; snprintf(b, sizeof b, "%06X", i & 0xFFFFFF); return b; }
const char* dir16(float deg) {
    static const char* n[16] = {"N", "NNE", "NE", "ENE", "E", "ESE", "SE", "SSE", "S", "SSW", "SW", "WSW", "W", "WNW", "NW", "NNW"};
    return n[((int)std::lround(deg / 22.5f) % 16 + 16) % 16];
}

void setPosition(App& a, double lat, double lon) {
    S.lat = std::max(-90.0, std::min(90.0, lat)); S.lon = std::max(-180.0, std::min(180.0, lon));
    S.haveRef = true;
    plat::prefs().setD("adsbLat", S.lat); plat::prefs().setD("adsbLon", S.lon);
    S.map.lat = S.lat; S.map.lon = S.lon;
    snprintf(S.posText, sizeof S.posText, "%.5f, %.5f", S.lat, S.lon);
    savePrefs(a);
}

void positionControls(App& a) {
    ImGui::TextDisabled("%s", tr("receiver position"));
    ImGui::SameLine(0, 5 * gUi);
    ImGui::SetNextItemWidth(std::min(200 * gUi, ImGui::GetContentRegionAvail().x));
    const bool enter = ImGui::InputText("##p3pos", S.posText, sizeof S.posText, ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine(0, 5 * gUi);
    if (ImGui::Button(tr("Set")) || enter) {
        double la, lo;
        if (parseCoordinates(S.posText, la, lo)) { setPosition(a, la, lo); S.msg = tr("position set"); }
        else if (fromMaidenhead(S.posText, la, lo)) { setPosition(a, la, lo); S.msg = tr("position set from the locator"); }
        else S.msg = tr("not a position: try 54.687, 25.280 or a locator such as KO24");
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Where your antenna is (decimal degrees, degrees minutes seconds, or a Maidenhead locator). It gives the distance and bearing of every aircraft. The same setting as the ADS-B screen's."));
    if (!S.msg.empty()) { ImGui::SameLine(0, 8 * gUi); ImGui::TextDisabled("%s", S.msg.c_str()); }
}

void tableView(const dect2::P3iTelemetry& t) {
    if (!ImGui::BeginTable("##p3t", 9, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_BordersInnerV, ImVec2(0, ImGui::GetContentRegionAvail().y))) return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn(tr("ICAO")); ImGui::TableSetupColumn(tr("Type code")); ImGui::TableSetupColumn(tr("Altitude")); ImGui::TableSetupColumn(tr("Speed"));
    ImGui::TableSetupColumn(tr("Track")); ImGui::TableSetupColumn(tr("Level")); ImGui::TableSetupColumn(tr("Heard")); ImGui::TableSetupColumn(tr("Distance"));
    ImGui::TableSetupColumn(tr("Packets"), ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableHeadersRow();
    for (const auto& ac : t.aircraft) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        if (ImGui::Selectable(idText(ac.id).c_str(), S.sel == ac.id, ImGuiSelectableFlags_SpanAllColumns)) S.sel = S.sel == ac.id ? 0xFFFFFFFFu : ac.id;
        ImGui::TableNextColumn(); ImGui::Text("%d", ac.acTypeRaw);
        ImGui::TableNextColumn(); ImGui::Text("%d m", ac.altM);
        ImGui::TableNextColumn(); ImGui::Text("%.0f kt", ac.speedKt);
        ImGui::TableNextColumn(); ImGui::Text("%.0f %s", ac.trackDeg, dir16(ac.trackDeg));
        ImGui::TableNextColumn(); ImGui::Text("%.0f dB", ac.levelDb);
        ImGui::TableNextColumn(); ImGui::Text("%.0f s ago", ac.ageSec);
        ImGui::TableNextColumn(); if (ac.hasRange) ImGui::Text("%.1f km %s", ac.distKm, dir16(ac.bearingDeg)); else ImGui::TextDisabled("-");
        ImGui::TableNextColumn(); ImGui::Text("%u", ac.packets);
    }
    ImGui::EndTable();
}

void mapView(const dect2::P3iTelemetry& t) {
    const float h = std::max(120.f, ImGui::GetContentRegionAvail().y - 4 * gUi);
    const ImVec2 size(ImGui::GetContentRegionAvail().x, h);
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    adsbmap::draw(S.map, size);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(p0, ImVec2(p0.x + size.x, p0.y + size.y), true);
    if (S.haveRef) {
        const ImVec2 q = adsbmap::project(S.lat, S.lon);
        dl->AddCircleFilled(q, 5 * gUi, ImGui::GetColorU32(ImGuiCol_Text));
        dl->AddCircle(q, 8 * gUi, ImGui::GetColorU32(ImGuiCol_WindowBg), 0, 1.5f);
    }
    ImVec2 click;
    const bool clicked = adsbmap::clickedAt(click);
    float bestD = 14 * gUi;
    for (const auto& ac : t.aircraft) {
        const ImVec2 q = adsbmap::project(ac.lat, ac.lon);
        const bool sel = S.sel == ac.id;
        const ImU32 col = adsbmap::acColour(adsbmap::AcSrc::Adsl, ac.ageSec);
        if (ac.track.size() > 1) {
            ImVec2 prev = adsbmap::project(ac.track[0].lat, ac.track[0].lon);
            for (size_t i = 1; i < ac.track.size(); i++) {
                const ImVec2 p = adsbmap::project(ac.track[i].lat, ac.track[i].lon);
                dl->AddLine(prev, p, (col & 0x00FFFFFF) | 0x90000000, 1.5f);
                prev = p;
            }
        }
        const float r = (sel ? 13.f : 11.f) * gUi, hd = ac.trackDeg * 3.14159265f / 180.f, ch = std::cos(hd), sh = std::sin(hd);
        auto gv = [&](float x, float y) { return ImVec2(q.x + (x * ch - y * sh) * r, q.y + (x * sh + y * ch) * r); };
        ImVec2 g[12] = { gv(0, -1), gv(0.08f, -0.2f), gv(1.15f, 0.05f), gv(1.15f, 0.18f), gv(0.08f, 0.08f), gv(0.07f, 0.55f),
                         gv(-0.07f, 0.55f), gv(-0.08f, 0.08f), gv(-1.15f, 0.18f), gv(-1.15f, 0.05f), gv(-0.08f, -0.2f), gv(0, -1) };
        dl->AddConcavePolyFilled(g, 12, col);
        dl->AddPolyline(g, 12, sel ? ImGui::GetColorU32(ImGuiCol_Text) : ImGui::GetColorU32(ImGuiCol_WindowBg, 0.6f), ImDrawFlags_Closed, sel ? 1.6f : 1.f);
        char b[64]; snprintf(b, sizeof b, "%s  %dm", idText(ac.id).c_str(), ac.altM);
        if (adsbmap::labelsAt(S.map.zoom, sel)) adsbmap::mapLabel(dl, ImVec2(q.x + 9 * gUi, q.y - 7 * gUi), ImGui::GetColorU32(ImGuiCol_Text, 0.9f), b);
        if (clicked) { const float dd = std::hypot(click.x - q.x, click.y - q.y); if (dd < bestD) { bestD = dd; S.sel = ac.id; } }
    }
    dl->PopClipRect();
    adsbmap::legend(size.x, "%u aircraft on the map", t.aircraftCount);
}

// proximity alert: the receiver position is the station. An aircraft that enters the distance and altitude band alerts once (banner and sound)
void proxFeed(App& a, const dect2::P3iTelemetry& t) {
    if (!S.prox.on || !S.haveRef) { S.proxWatch.clear(); return; }
    std::vector<uint32_t> ids;
    for (const auto& ac : t.aircraft) {
        ids.push_back(ac.id);
        const dect2::p3iprox::Geo g = dect2::p3iprox::geometry(S.lat, S.lon, 0, ac.lat, ac.lon, ac.altM);
        if (!S.proxWatch.update(ac.id, S.prox, g)) continue;
        char num[96];
        snprintf(num, sizeof num, "%.1f km  %s %.0f  %+.0f m", g.distKm, tr("bearing"), g.bearingDeg, g.relAltM);
        automationapp::alertNow(a, std::string(tr("P3i proximity")) + " " + idText(ac.id), num, true);
    }
    S.proxWatch.keepOnly(ids);
}

void proxControls() {
    if (ImGui::Checkbox(tr("Proximity alert"), &S.prox.on)) { plat::prefs().setI("p3iProxOn", S.prox.on ? 1 : 0); plat::prefs().flush(); }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Alerts once when an aircraft enters the distance and altitude band around the receiver position. Off by default."));
    ImGui::SameLine(0, 8 * gUi);
    ImGui::SetNextItemWidth(90 * gUi);
    if (ImGui::InputDouble("km##p3pkm", &S.prox.radiusKm, 0.5, 1.0, "%.1f")) {
        S.prox.radiusKm = std::clamp(S.prox.radiusKm, 0.5, 200.0); plat::prefs().setD("p3iProxKm", S.prox.radiusKm); plat::prefs().flush();
    }
    ImGui::SameLine(0, 8 * gUi);
    ImGui::SetNextItemWidth(90 * gUi);
    if (ImGui::InputDouble("m##p3pm", &S.prox.bandM, 50.0, 100.0, "%.0f")) {
        S.prox.bandM = std::clamp(S.prox.bandM, 10.0, 5000.0); plat::prefs().setD("p3iProxM", S.prox.bandM); plat::prefs().flush();
    }
    ImGui::SameLine(0, 8 * gUi);
    ImGui::TextDisabled("%s", tr("distance and +/- altitude band"));
}

void tab(App& a) {
    loadState();
    subNav("p3v", S.view, {"Map", "Table"});
    ImGui::SameLine(0, 12 * gUi);
    positionControls(a);
    proxControls();
    if (S.view == 0) { ImGui::SameLine(0, 12 * gUi); adsbmap::tileControls("never the position itself"); }
    if (!live(a)) { ImGui::TextDisabled("%s", a.engine.running() ? tr("starting") : tr("stopped")); return; }
    const dect2::P3iTelemetry& t = a.rx.p3i;
    if (t.aircraft.empty()) ImGui::TextDisabled("%s", t.state >= 1 ? tr("energy on 869.525 MHz, no decodable packet yet") : tr("listening on 869.525 MHz (tune it, at least 400 ksps)"));
    if (S.view == 0) mapView(t); else tableView(t);
}

void list(App& a) {
    if (!live(a)) { ImGui::TextDisabled("%s", a.engine.running() ? tr("starting") : tr("stopped")); return; }
    const dect2::P3iTelemetry& t = a.rx.p3i;
    if (ImGui::BeginTable("##p3l", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit, ImVec2(0, ImGui::GetContentRegionAvail().y))) {
        ImGui::TableSetupColumn("ICAO"); ImGui::TableSetupColumn(tr("Speed"), ImGuiTableColumnFlags_WidthStretch); ImGui::TableSetupColumn(tr("Alt"));
        for (const auto& ac : t.aircraft) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::PushStyleColor(ImGuiCol_Text, ac.ageSec < 10 ? pal::okGreen() : ImGui::GetStyleColorVec4(ImGuiCol_Text));
            if (ImGui::Selectable(idText(ac.id).c_str(), S.sel == ac.id, ImGuiSelectableFlags_SpanAllColumns)) S.sel = ac.id;
            ImGui::PopStyleColor();
            ImGui::TableNextColumn(); ImGui::Text("%.0f kt", ac.speedKt);
            ImGui::TableNextColumn(); ImGui::Text("%d", ac.altM);
        }
        ImGui::EndTable();
    }
    if (t.aircraft.empty()) ImGui::TextDisabled("%s", tr("no aircraft heard yet"));
}

void receiver(App& a) {
    if (!live(a)) { ImGui::TextDisabled("%s", a.engine.running() ? tr("starting") : tr("stopped")); return; }
    const dect2::P3iTelemetry& t = a.rx.p3i;
    kvRow(a, "state", "%s", dect2::p3iSummary(t).c_str());
    kvRow(a, "packets", "%llu good, %llu failed the checks", (unsigned long long)t.blocksOk, (unsigned long long)t.blocksBad);
    kvRow(a, "signal", "%.1f dB over the noise, noise %.1f dB", t.snrDb, t.noiseDb);
    kvRow(a, "farthest", "%.1f km", t.maxRangeKm);
    kvRow(a, "input", "%.3f Msps", t.inputRate / 1e6);
    ImGui::Spacing();
    ImGui::PushTextWrapPos(0);
    ImGui::TextDisabled("%s", tr("Receive only. PilotAware P3i: 2-FSK 38.4 kbit/s on 869.525 MHz. Positions are what the aircraft broadcast openly. The aircraft type is shown as the raw code (its numbering is not public); no climb rate is sent."));
    ImGui::PopTextWrapPos();
}

void decoder(App& a, bool&) {
    loadState();
    positionControls(a);
    flowNext();
    if (resultsClearButton("p3i")) { a.engine.p3i().clearResults(); S.sel = 0xFFFFFFFFu; }
}

void synth(App& a, bool& changed) {
    loadState();
    SynthConfig& sc = a.tune.synth;
    ImGui::TextDisabled("%s", tr("simulated aircraft around the receiver position, four made-up devices"));
    if (sc.modeVal[0] != S.lat || sc.modeVal[1] != S.lon) { sc.modeVal[0] = S.lat; sc.modeVal[1] = S.lon; changed = true; }
}

void status(App& a) {
    const bool run = a.engine.running(), on = live(a);
    const SignalStats& st = a.spec.stats;
    const AdcStatus adc = classifyAdc(st.rmsDbfs, st.peak, st.clipFraction);
    lamp("IQ", run ? (adc == AdcStatus::Overload ? 3 : (adc == AdcStatus::Good ? 1 : 2)) : 0, (int)Ic::Wave); flowNext(12 * gUi);
    lamp(tr("Packets"), !on ? 0 : a.rx.p3i.state >= 2 ? 1 : 0); flowNext(10 * gUi);
    ImGui::TextDisabled("|"); flowNext(10 * gUi);
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", tr("State")); ImGui::SameLine(0, 5 * gUi);
    ImGui::PushFont(a.mono, 0); ImGui::TextUnformatted(!on ? (run ? tr("starting") : tr("stopped")) : dect2::p3iSummary(a.rx.p3i).c_str()); ImGui::PopFont();
}

void summary(const App& a, std::string& l1, std::string& l2) {
    l1 = "PilotAware P3i";
    if (live(a)) l2 = dect2::p3iSummary(a.rx.p3i);
}

void tick(App& a) {
    loadState();
    if (S.pushedLat != S.lat || S.pushedLon != S.lon) {
        S.pushedLat = S.lat; S.pushedLon = S.lon;
        if (S.haveRef) a.engine.p3i().setReference(S.lat, S.lon); else a.engine.p3i().clearReference();
    }
    if (live(a)) proxFeed(a, a.rx.p3i); else S.proxWatch.clear();
}

} // namespace

extern const ModeUi kP3iUi;
const ModeUi kP3iUi = {
    .sideTitle = "AIRCRAFT",
    .tabName = "Aircraft",
    .tabIcon = Ic::Signal,
    .tab = tab,
    .receiver = receiver,
    .list = list,
    .status = status,
    .summary = summary,
    .decoder = decoder,
    .synth = synth,
    .tick = tick,
};
