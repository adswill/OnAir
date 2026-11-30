// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// DGPS beacon screens: the station ID, bit rate, carrier offset, level, message counts, the decoded messages (corrections, reference station position, almanac, text).
#include "app.h"
#include "dect2/common/time_fmt.h"
#include "dect2/dgps/dgps_engine.h"
#include "dect2/dgps/dgps_scan.h"
#include "state/results_export.h"
#include <ctime>
#include "../adsb/adsb_map.h"
#include "ui/kit/theme_tokens.h"
#include "ui/ui_common.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace {

bool live(const App& a) { return a.rx.standard == 121; }   // family 120, engine standard 122, active standard 121

struct MapState { adsbmap::View map; bool follow = true, loaded = false; int view = 0; std::string msg; } M;

// the beacons known: the reference station of this signal (type 3, its range from the almanac) and the almanac (type 7)
struct Station { int id; double lat, lon, khz; int rangeKm, bitRate; bool reference; };
std::vector<Station> stationsOf(const dect2::DgpsTelemetry& t) {
    std::vector<Station> v;
    int refRange = 0; double refKhz = 0; int refRate = 0;
    for (const dect2::DgpsBeacon& b : t.almanac) if (b.stationId == t.stationId) { refRange = b.rangeKm; refKhz = b.frequencyKhz; refRate = b.bitRate; }
    if (t.hasPosition) v.push_back({t.stationId, t.lat, t.lon, refKhz, refRange, refRate ? refRate : (int)t.bitRate, true});
    for (const dect2::DgpsBeacon& b : t.almanac) if (!(t.hasPosition && b.stationId == t.stationId)) v.push_back({b.stationId, b.latitude, b.longitude, b.frequencyKhz, b.rangeKm, b.bitRate, false});
    return v;
}

bool exportStations(const std::string& path, const std::vector<Station>& v) {
    FILE* f = fopen(path.c_str(), "w");
    if (!f) return false;
    fprintf(f, "station,latitude,longitude,frequency_khz,range_km,bit_rate,reference\n");
    for (const Station& s : v) fprintf(f, "%d,%.5f,%.5f,%.1f,%d,%d,%d\n", s.id, s.lat, s.lon, s.khz, s.rangeKm, s.bitRate, s.reference ? 1 : 0);
    fclose(f);
    return true;
}

void mapView(App&, const dect2::DgpsTelemetry& t) {
    const std::vector<Station> st = stationsOf(t);
    if (!M.loaded) { M.loaded = true; M.map.zoom = 6; }
    if (ImGui::SmallButton("Save the station list...")) {
        const std::string p = saveFileDialog("dgps-stations.csv");
        if (!p.empty()) M.msg = exportStations(p, st) ? "saved" : "could not write the file";
    }
    if (!M.msg.empty()) { ImGui::SameLine(); ImGui::TextDisabled("%s", M.msg.c_str()); }
    const ImVec2 size(ImGui::GetContentRegionAvail().x, std::max(120.f, ImGui::GetContentRegionAvail().y));
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    if (M.follow && t.hasPosition) { M.map.lat = t.lat; M.map.lon = t.lon; }
    const double lat0 = M.map.lat, lon0 = M.map.lon; const int zoom0 = M.map.zoom;
    adsbmap::draw(M.map, size);
    adsbmap::fullCorner(p0, size);
    if (M.map.lat != lat0 || M.map.lon != lon0 || M.map.zoom != zoom0) M.follow = false;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(p0, ImVec2(p0.x + size.x, p0.y + size.y), true);
    for (const Station& s : st) {
        const ImVec2 q = adsbmap::project(s.lat, s.lon);
        const ImU32 col = s.reference ? kit::u32(kit::tokens().warn) : kit::u32(kit::tokens().textDim);
        const double km = s.rangeKm > 0 ? s.rangeKm : (s.reference ? 150.0 : 0.0);   // an unannounced range: a typical 150 km for the reference station
        if (km > 0) {
            const float rpx = std::fabs(adsbmap::project(s.lat + km / 111.32, s.lon).y - q.y);
            if (rpx > 2 && rpx < 6000) dl->AddCircle(q, rpx, (col & 0x00FFFFFF) | ((s.reference ? 200u : 90u) << 24), 72, 1.5f * gUi);
        }
        dl->AddCircleFilled(q, (s.reference ? 6.f : 4.f) * gUi, col);
        dl->AddCircle(q, (s.reference ? 6.f : 4.f) * gUi, adsbmap::tint(adsbmap::panelColour(), 200));
        if (s.reference || adsbmap::labelsAt(M.map.zoom, false)) {
            char b[64]; if (s.khz > 0) snprintf(b, sizeof b, "%d  %.1f kHz", s.id, s.khz); else snprintf(b, sizeof b, "%d", s.id);
            const unsigned c = adsbmap::overlayText();
            dl->AddText(ImVec2(q.x + 9 * gUi, q.y - 7 * gUi), adsbmap::tint(c, 230), b);
        }
    }
    dl->PopClipRect();
    ImGui::SetCursorScreenPos(ImVec2(p0.x + 8 * gUi, p0.y + 8 * gUi));
    mapCornerButtons(M.map, M.follow, "never the position itself");
    ImGui::SetCursorScreenPos(ImVec2(p0.x + 8 * gUi, p0.y + size.y - ImGui::GetTextLineHeight() - 6 * gUi));
    if (st.empty()) adsbmap::legend(size.x, "no reference station position yet (message type 3)");
    else adsbmap::legend(size.x, "%zu stations, ring = range", st.size());
    ImGui::SetCursorScreenPos(ImVec2(p0.x, p0.y + size.y));
    ImGui::Dummy(ImVec2(0, 0));
}

std::string typesText(const dect2::DgpsTelemetry& t) {
    if (t.typesSeen.empty()) return "-";
    std::string s;
    for (int ty : t.typesSeen) {
        if (!s.empty()) s += ", ";
        s += std::to_string(ty);
    }
    return s;
}

// the band scan: steps the radio across the channel plan, one dwell per channel, and keeps one row per station heard
struct ScanState { bool on = false, tuned = false; int step = 0; double dwellStart = 0; uint64_t blocksAtStart = 0; std::vector<dect2::dgps::scan::Heard> heard; std::string note; } SC;

void scanTick(App& a, const dect2::DgpsTelemetry& t) {
    namespace sc = dect2::dgps::scan;
    if (!SC.on) return;
    if (!live(a)) { SC.on = false; return; }
    const sc::Plan p;
    const double now = ImGui::GetTime();
    if (SC.tuned) {
        if (t.blocksOk > SC.blocksAtStart)
            sc::noteHeard(SC.heard, t.stationId, sc::beaconKhz(sc::channelKhz(p, SC.step), t.cfoHz), (float)t.levelDb, (int)t.bitRate, (long long)std::time(nullptr));
        if (!sc::dwellDone(SC.dwellStart, now, p.dwellSec)) return;
        SC.step = sc::nextStep(SC.step, sc::stepCount(p));
    }
    const double khz = sc::channelKhz(p, SC.step);
    a.freqMhz = khz / 1000.0;
    a.tune.centerHz = khz * 1000.0 + dect2::dgpsTuning().tuneOffsetHz;   // the radio sits the mode's tune offset above the beacon
    a.engine.retune(a.tune);   // no reset: the list stays
    SC.tuned = true; SC.dwellStart = now; SC.blocksAtStart = t.blocksOk;
}

void scanView(App&) {
    namespace sc = dect2::dgps::scan;
    const sc::Plan p;
    if (ImGui::SmallButton(SC.on ? tr("Stop scan") : tr("Scan band"))) {
        SC.on = !SC.on;
        if (SC.on) { SC.tuned = false; SC.step = 0; }
    }
    ImGui::SameLine();
    helpHint(tr("283.5 - 325 kHz, 0.5 kHz steps"), tr("About 6 s on each channel, so a whole frame fits. Every station heard is listed once with its strongest frequency; Stop keeps the list."));
    if (SC.on && SC.tuned) {
        char b[96]; snprintf(b, sizeof b, "%s %.1f kHz", tr("listening on"), sc::channelKhz(p, SC.step));
        ImGui::TextDisabled("%s", b);
    }
    if (SC.heard.empty()) {
        ImGui::TextDisabled("%s", tr("no stations heard yet"));
    } else if (ImGui::BeginTable("dgscan", 5, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupColumn(tr("Station ID")); ImGui::TableSetupColumn(tr("Frequency")); ImGui::TableSetupColumn(tr("Level"));
        ImGui::TableSetupColumn(tr("Bit rate")); ImGui::TableSetupColumn(tr("Last heard"));
        ImGui::TableHeadersRow();
        for (const sc::Heard& h : SC.heard) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn(); ImGui::Text("%d", h.stationId);
            ImGui::TableNextColumn(); ImGui::Text("%.1f kHz", h.khz);
            ImGui::TableNextColumn(); ImGui::Text("%.0f dBFS", h.levelDb);
            ImGui::TableNextColumn(); ImGui::Text("%d bit/s", h.bitRate);
            ImGui::TableNextColumn(); ImGui::Text("%s", dect2::timefmt::clock(h.lastUnix).c_str());
        }
        ImGui::EndTable();
    }
    resexp::Table x;
    x.cols = {"station_id", "frequency_khz", "level_dbfs", "bit_rate", "hits", "time"};
    for (const sc::Heard& h : SC.heard)
        x.add({std::to_string(h.stationId), resexp::num(h.khz, 1), resexp::num(h.levelDb, 0), std::to_string(h.bitRate), std::to_string(h.hits),
               dect2::timefmt::showUtc(h.lastUnix)}, (double)h.lastUnix);
    resexp::saveButton(x, "dgpsscan", SC.note, "svdgpsscan");
    if (!SC.note.empty()) { ImGui::SameLine(); ImGui::TextDisabled("%s", SC.note.c_str()); }
}

void tab(App& a) {
    scanTick(a, a.rx.dgps);
    if (!live(a)) {
        ImGui::TextDisabled("%s", a.engine.running() ? "starting" : "tune to about 300 kHz (283.5 - 325 kHz) and start the receiver");
        return;
    }
    const dect2::DgpsTelemetry& t = a.rx.dgps;
    subNav("dgpsv", M.view, {"Messages", "Map", "Scan"});
    if (M.view == 1) { mapView(a, t); return; }
    if (M.view == 2) { scanView(a); return; }
    ImGui::Text("DGPS beacon: MSK at %.0f bit/s, RTCM SC-104 messages", t.dataValid ? t.bitRate : 200.0);
    ImGui::Spacing();
    if (t.dataValid) ImGui::Text("Station ID: %d", t.stationId);
    else ImGui::TextDisabled("Station ID: -");
    ImGui::Text("Carrier offset: %+.1f Hz", t.cfoHz);
    ImGui::Text("Level: %.0f dBFS", t.levelDb);
    ImGui::Text("Frames: %llu, complete messages: %llu, words with bad parity: %llu", (unsigned long long)t.blocksOk, (unsigned long long)t.messagesComplete, (unsigned long long)t.wordsBad);
    ImGui::Text("Message types seen: %s", typesText(t).c_str());
    if (t.dataValid) ImGui::Text("Last frame: type %d, Z-count %d (0.6 s units), health %d", t.lastType, t.zcount, t.health);
    if (t.hasPosition) ImGui::Text("Reference station: %.5f, %.5f, %.1f m above the ellipsoid", t.lat, t.lon, t.height);
    if (t.satellites) ImGui::Text("Satellites corrected: %d", t.satellites);
    if (!t.specialText.empty()) ImGui::Text("Station message: %s", t.specialText.c_str());
    if (!t.almanac.empty() && ImGui::BeginTable("dgalm", 6, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupColumn("Beacon"); ImGui::TableSetupColumn("Frequency"); ImGui::TableSetupColumn("Position"); ImGui::TableSetupColumn("Range"); ImGui::TableSetupColumn("Bit rate"); ImGui::TableSetupColumn("Health");
        ImGui::TableHeadersRow();
        for (const dect2::DgpsBeacon& b : t.almanac) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn(); ImGui::Text("%d", b.stationId);
            ImGui::TableNextColumn(); ImGui::Text("%.1f kHz", b.frequencyKhz);
            ImGui::TableNextColumn(); ImGui::Text("%.3f, %.3f", b.latitude, b.longitude);
            ImGui::TableNextColumn(); ImGui::Text("%d km", b.rangeKm);
            ImGui::TableNextColumn(); ImGui::Text("%d bit/s", b.bitRate);
            ImGui::TableNextColumn(); ImGui::Text("%d", b.health);
        }
        ImGui::EndTable();
    }
    ImGui::Spacing();
    ImGui::TextDisabled("Input %.0f Hz, centre %.4f MHz", t.inputRate, t.centerHz / 1e6);
    if (!t.dataValid) ImGui::TextDisabled("listening: no frame with a good header yet");
}

void receiver(App& a) {
    if (!live(a)) return;
    const dect2::DgpsTelemetry& t = a.rx.dgps;
    ImGui::Text("%s", dect2::dgpsSummary(t).c_str());
    ImGui::Text("frames %llu, level %.1f dBFS, offset %+.1f Hz", (unsigned long long)t.blocksOk, t.levelDb, t.cfoHz);
}

void list(App& a) {
    if (!live(a)) return;
    const dect2::DgpsTelemetry& t = a.rx.dgps;
    if (ImGui::BeginTable("dgmsg", 5, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Type"); ImGui::TableSetupColumn("Station"); ImGui::TableSetupColumn("Z-count"); ImGui::TableSetupColumn("Health"); ImGui::TableSetupColumn("Content", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();
        for (const dect2::DgpsMessageRow& r : t.rows) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn(); ImGui::Text("%d", r.type);
            ImGui::TableNextColumn(); ImGui::Text("%d", r.station);
            ImGui::TableNextColumn(); ImGui::Text("%d", r.zcount);
            ImGui::TableNextColumn(); ImGui::Text("%d", r.health);
            ImGui::TableNextColumn(); ImGui::TextUnformatted(r.text.c_str());
        }
        ImGui::EndTable();
    }
}
void tick(App&) {}

void status(App& a) {
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("State");
    ImGui::SameLine();
    ImGui::TextUnformatted(live(a) ? dect2::dgpsSummary(a.rx.dgps).c_str() : (a.engine.running() ? "starting" : "stopped"));
}

void summary(const App& a, std::string& l1, std::string& l2) {
    l1 = "DGPS beacon";
    if (live(a)) l2 = dect2::dgpsSummary(a.rx.dgps);
}

} // namespace

extern const ModeUi kDgpsUi;
const ModeUi kDgpsUi = {
    .sideTitle = "MESSAGES",
    .tabName = "DGPS",
    .tabIcon = Ic::Radio,
    .tab = tab,
    .receiver = receiver,
    .list = list,
    .status = status,
    .summary = summary,
    .tick = tick,
};
