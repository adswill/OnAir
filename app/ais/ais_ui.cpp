// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// AIS screens: the map of vessels (the ADS-B map underneath), the vessel table, the detail panel, the message counters
// with the rates of the channels (AIS 1, AIS 2, and the long-range channels 75 and 76 when the capture holds them), the raw NMEA log, and the
// Satellite AIS panel (ais_sat_ui.cpp).
#include "map/my_location.h"
#include "../d40/d40_ui.h"
#include "../panels/photo_links_ui.h"
#include "ui/kit/mode_panel.h"
#include "ui/kit/session_list.h"
#include "ui/kit/mode_frame.h"
#include "ui/kit/mode_export_ui.h"
#include "dect2/export/mode_exports.h"
#include "app.h"
#include "dect2/common/diag.h"
#include "dect2/net/feeds.h"
#include "ais/ais_seen_ui.h"
#include "state/results_export.h"
#include "../adsb/adsb_map.h"
#include "map/rangeplot_ui.h"
#include "dect2/ais/ais_tel.h"
#include "dect2/ais/ais_apps.h"
#include "ais_sat_ui.h"
#include "ais_alerts_ui.h"
#include "dect2/ais/ais_mid.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <ctime>

namespace {

using dect2::AisVessel;

struct State {
    bool loaded = false;
    int view = 1;                    // 1 table (Live), 0 map, 2 messages, 3 NMEA, 4 range, 5 satellite
    uint32_t sel = 0;                // the selected station (MMSI), 0 = none
    adsbmap::View map;
    bool showReports = true;         // weather stations, area notices and the like on the map (Reports view)
    bool mapFollow = true;           // the map fits the stations until the user drags it
    int sortCol = 4, sortDir = 1;    // table: the column and the direction (1 ascending); starts on "heard"
    bool nmeaScroll = true;
    int labels = 0;                  // map labels: 0 from zoom 10 on (and the selected one), 1 off (only the selected and the hovered vessel), 2 always
    RangeView range;                 // the receiver-range plot (Range view)
    uint64_t rangeSeq = 0;
};
State S;

bool live(const App& a) { return a.rx.standard == 15; }   // the engine reports its standard code minus one

void loadState() {
    if (S.loaded) return;
    S.loaded = true;
    plat::Prefs& d = plat::prefs();
    S.map.zoom = (int)d.getI("aisZoom", 9);
    S.labels = std::max(0, std::min(2, (int)d.getI("aisLabels", 0)));
}

std::string mmsiText(uint32_t m) { char b[16]; snprintf(b, sizeof b, "%09u", m); return b; }

// the country of the MMSI's MID as the ISO code (the flag state), "-" when it has none; the long form for tooltips
std::string flagText(uint32_t mmsi) { const dect2::AisMmsiInfo i = dect2::aisMmsiInfo(mmsi); return *i.iso ? i.iso : "-"; }
std::string countryLong(uint32_t mmsi) {
    const dect2::AisMmsiInfo i = dect2::aisMmsiInfo(mmsi);
    return *i.country ? std::string(i.country) + " (" + i.iso + ")" : i.mid ? std::string(tr("unknown country")) + " (MID " + std::to_string(i.mid) + ")" : std::string("-");
}
std::string nameOf(const AisVessel& v) { return v.name.empty() ? mmsiText(v.mmsi) : v.name; }

const char* chLabel(char c) { return dect2::aisChannelLabel(dect2::aisChannelIndex(c)); }

std::string utcClock(double t) {
    if (t <= 0) return "-";
    const time_t s = (time_t)t;
    struct tm g{};
#ifdef _WIN32
    gmtime_s(&g, &s);
#else
    gmtime_r(&s, &g);
#endif
    char b[40]; snprintf(b, sizeof b, "%04d-%02d-%02d %02d:%02d:%06.3f UTC", g.tm_year + 1900, g.tm_mon + 1, g.tm_mday, g.tm_hour, g.tm_min, g.tm_sec + (t - std::floor(t)));
    return b;
}

std::string ageText(float s) {
    char b[24];
    if (s < 90) snprintf(b, sizeof b, "%.0f s", s);
    else if (s < 5400) snprintf(b, sizeof b, "%.0f min", s / 60);
    else snprintf(b, sizeof b, "%.1f h", s / 3600);
    return b;
}

// colour by what the station is: ship types in groups, the other classes by class
ImU32 vesselColour(const AisVessel& v, float alpha = 1.f) {
    int r, g, b;
    switch (v.cls) {
    case dect2::AIS_CLASS_BASE: r = 225; g = 228; b = 232; break;
    case dect2::AIS_CLASS_ATON: r = 240; g = 205; b = 70; break;
    case dect2::AIS_CLASS_SAR: r = 235; g = 70; b = 70; break;
    default: {
        const int t = v.shipType;
        if (t >= 70 && t < 80) { r = 110; g = 205; b = 120; }          // cargo
        else if (t >= 80 && t < 90) { r = 225; g = 100; b = 90; }      // tanker
        else if (t >= 60 && t < 70) { r = 90; g = 150; b = 240; }      // passenger
        else if (t == 30) { r = 240; g = 150; b = 60; }                // fishing
        else if (t == 36 || t == 37) { r = 185; g = 140; b = 240; }    // sailing, pleasure
        else if ((t >= 50 && t < 60) || (t >= 31 && t <= 35)) { r = 80; g = 205; b = 200; }   // tug, pilot, port and service craft
        else if (t >= 40 && t < 50) { r = 240; g = 190; b = 90; }      // high-speed
        else { r = 150; g = 154; b = 158; }                            // not known
    }
    }
    return IM_COL32(r, g, b, (int)(255 * alpha));
}

// a ship seen from above, bow to the heading; stations that sit still are a diamond
void drawShip(ImDrawList* dl, ImVec2 c, float deg, float r, ImU32 fill, bool outline) {
    static const float pts[5][2] = {{0, -1}, {0.55f, -0.35f}, {0.55f, 0.8f}, {-0.55f, 0.8f}, {-0.55f, -0.35f}};
    const float h = deg * (float)M_PI / 180.f, ch = std::cos(h), sh = std::sin(h);
    ImVec2 q[5];
    for (int i = 0; i < 5; i++) q[i] = ImVec2(c.x + (pts[i][0] * ch - pts[i][1] * sh) * r, c.y + (pts[i][0] * sh + pts[i][1] * ch) * r);
    dl->AddConvexPolyFilled(q, 5, fill);
    dl->AddPolyline(q, 5, outline ? IM_COL32(255, 255, 255, 255) : IM_COL32(0, 0, 0, 150), ImDrawFlags_Closed, outline ? 1.6f : 1.f);
}

void drawMark(ImDrawList* dl, const AisVessel& v, ImVec2 q, bool sel) {
    const ImU32 col = vesselColour(v);
    const float r = (sel ? 8.f : 7.f) * gUi;
    if (v.cls == dect2::AIS_CLASS_ATON || v.cls == dect2::AIS_CLASS_BASE) {
        const ImVec2 d[4] = {{q.x, q.y - r}, {q.x + r * 0.8f, q.y}, {q.x, q.y + r}, {q.x - r * 0.8f, q.y}};
        dl->AddConvexPolyFilled(d, 4, col);
        dl->AddPolyline(d, 4, sel ? IM_COL32(255, 255, 255, 255) : IM_COL32(0, 0, 0, 150), ImDrawFlags_Closed, sel ? 1.6f : 1.f);
        return;
    }
    float dir = -1;
    if (v.heading >= 0 && v.heading < 360) dir = (float)v.heading;
    else if (v.cog >= 0 && v.cog < 360 && v.sog > 0.5f) dir = v.cog;
    if (dir < 0) {
        dl->AddCircleFilled(q, r * 0.6f, col);
        dl->AddCircle(q, r * 0.6f, sel ? IM_COL32(255, 255, 255, 255) : IM_COL32(0, 0, 0, 150), 16, sel ? 1.6f : 1.f);
    } else {
        drawShip(dl, q, dir, r, col, sel);
    }
}

// the first six-bit characters of an !AIVDM sentence carry the type and the MMSI
bool sentenceInfo(const std::string& s, int& type, uint32_t& mmsi) {
    size_t p = 0;
    for (int i = 0; i < 5; i++) { p = s.find(',', p); if (p == std::string::npos) return false; p++; }
    if (s.size() < p + 7) return false;
    uint64_t bits = 0;
    for (int i = 0; i < 7; i++) {
        int c = s[p + i] - 48;
        if (c > 40) c -= 8;
        bits = (bits << 6) | (uint64_t)(c & 63);
    }
    type = (int)(bits >> 36);
    mmsi = (uint32_t)((bits >> 4) & 0x3FFFFFFFu);
    return true;
}

const dect2::AisVessel* findVessel(const dect2::AisTelemetry& t, uint32_t mmsi) {
    if (!mmsi) return nullptr;
    for (const auto& v : t.vessels) if (v.mmsi == mmsi) return &v;
    return nullptr;
}

const char* msgName(int t) {
    static const char* const n[28] = {"Other types", "Position report A", "Position report A", "Position report A", "Base station report",
        "Static and voyage data", "Addressed binary", "Binary acknowledge", "Broadcast binary", "SAR aircraft position", "UTC inquiry",
        "UTC response", "Addressed safety text", "Safety acknowledge", "Safety broadcast", "Interrogation", "Assignment command",
        "DGNSS broadcast", "Position report B", "Position report B, extended", "Data link management", "Aid to navigation",
        "Channel management", "Group assignment", "Static data B", "Single slot binary", "Multi slot binary", "Long range position"};
    return t >= 0 && t < 28 ? n[t] : "";
}

// ---------------------------------------------------------------- the detail panel

void detail(App& a) {
    const dect2::AisTelemetry& t = a.rx.ais;
    const AisVessel* v = live(a) ? findVessel(t, S.sel) : nullptr;
    if (!v) {
        { ImGui::PushTextWrapPos(0); ImGui::TextDisabled("%s", !live(a) ? tr("start the receiver") : t.vessels.empty() ? tr("no stations heard yet") : tr("click a station")); ImGui::PopTextWrapPos(); }
        return;
    }
    ImGui::TextColored(pal::heading(), "%s", nameOf(*v).c_str());
    ImGui::SameLine();
    ImGui::TextDisabled("%s", dect2::aisClassText(v->cls));
    char b[96];
    auto kv = [&](const char* k, const char* s) {
        ImGui::TextDisabled("%s", k); kvColumn(96 * gUi);
        ImGui::PushFont(a.mono, 0); ImGui::PushTextWrapPos(0); ImGui::TextUnformatted(s); ImGui::PopTextWrapPos(); ImGui::PopFont();
    };
    kv("MMSI", mmsiText(v->mmsi).c_str());
    kv(tr("MMSI type"), tr(dect2::aisMmsiKindText(dect2::aisMmsiInfo(v->mmsi).kind)));
    kv(tr("country"), countryLong(v->mmsi).c_str());
    if (!v->callsign.empty()) kv("call sign", v->callsign.c_str());
    if (v->imo) { snprintf(b, sizeof b, "%u", v->imo); kv("IMO", b); }
    if (v->shipType >= 0) { snprintf(b, sizeof b, "%s (%d)", dect2::aisShipTypeText(v->shipType), v->shipType); kv("type", b); }
    if (v->cls == dect2::AIS_CLASS_ATON && v->aidType >= 0) {
        snprintf(b, sizeof b, "type %d%s%s", v->aidType, v->virtualAid ? ", virtual" : "", v->offPosition ? ", off position" : "");
        kv("aid", b);
    }
    if (v->navStatus >= 0) kv("status", dect2::aisNavStatusText(v->navStatus));
    if (v->longRange) {
        snprintf(b, sizeof b, "message 27 x %u%s", v->longRangeMsgs, v->posLatency == 0 ? ", GNSS latency under 5 s" : v->posLatency == 1 ? ", GNSS latency 5 s or more" : "");
        kv("long range", b);
    }
    photolinks::shipButton(v->mmsi, v->imo, v->name);
    ImGui::Spacing();
    if (v->hasPos) { snprintf(b, sizeof b, v->lrPosition ? "%.4f, %.4f (1/10 min)" : "%.5f, %.5f", v->lat, v->lon); kv("position", b); { std::string mine = mylocmap::distanceBearingText(v->lat, v->lon); if (!mine.empty()) kv("from me", mine.c_str()); } } else kv("position", "-");
    snprintf(b, sizeof b, "%.1f kn", v->sog); kv("speed", v->sog >= 0 ? b : "-");
    snprintf(b, sizeof b, "%.1f deg", v->cog); kv("course", v->cog >= 0 ? b : "-");
    snprintf(b, sizeof b, "%d deg", v->heading); kv("heading", v->heading >= 0 && v->heading < 360 ? b : "-");
    if (v->hasRot) { snprintf(b, sizeof b, "%+.1f deg/min", v->rotDegMin); kv("turn", b); }
    if (v->altitudeM >= 0) { snprintf(b, sizeof b, "%d m", v->altitudeM); kv("altitude", b); }
    if (v->epfd >= 0) kv(tr("fix device"), v->epfd > 0 ? tr(dect2::aisEpfdText(v->epfd)) : "-");
    if (v->posAccuracy >= 0) kv(tr("fix accuracy"), v->posAccuracy ? tr("high, 10 m or better") : tr("low, over 10 m"));
    if (v->raim >= 0) kv("RAIM", v->raim ? tr("in use") : tr("not in use"));
    if (v->cls == dect2::AIS_CLASS_A || v->cls == dect2::AIS_CLASS_B || v->cls == dect2::AIS_CLASS_OTHER) {
        ImGui::Spacing();
        if (!v->destination.empty()) kv("destination", v->destination.c_str());
        if (v->etaMonth > 0 && v->etaDay > 0) {
            if (v->etaHour < 24) snprintf(b, sizeof b, "%02d-%02d %02d:%02d UTC", v->etaMonth, v->etaDay, v->etaHour, v->etaMin < 60 ? v->etaMin : 0);
            else snprintf(b, sizeof b, "%02d-%02d", v->etaMonth, v->etaDay);
            kv("ETA", b);
        }
        if (v->draughtM > 0) { snprintf(b, sizeof b, "%.1f m", v->draughtM); kv("draught", b); }
        if (v->dimA + v->dimB > 0 || v->dimC + v->dimD > 0) { snprintf(b, sizeof b, "%d x %d m", v->dimA + v->dimB, v->dimC + v->dimD); kv("length x beam", b); }
    }
    ImGui::Spacing();
    snprintf(b, sizeof b, "%u, last type %d, channel %s", v->messages, v->lastType, chLabel(v->channel)); kv("messages", b);
    kv("last heard", (ageText(v->ageSec) + " ago").c_str());
    if (v->lastUtc > 0) kv("received", utcClock(v->lastUtc).c_str());
    if (v->hasPos && ImGui::SmallButton("copy position")) { snprintf(b, sizeof b, "%.6f, %.6f", v->lat, v->lon); ImGui::SetClipboardText(b); }
    ImGui::Spacing();
    ImGui::TextDisabled("Last messages");
    int shown = 0;
    ImGui::PushFont(a.mono, 0);
    for (auto it = t.nmea.rbegin(); it != t.nmea.rend() && shown < 4; ++it) {
        int ty; uint32_t m;
        if (!sentenceInfo(*it, ty, m) || m != v->mmsi) continue;
        ImGui::TextWrapped("%d  %s", ty, it->c_str());
        shown++;
    }
    ImGui::PopFont();
    if (!shown) { ImGui::PushTextWrapPos(0); ImGui::TextDisabled("none in the last 50"); ImGui::PopTextWrapPos(); }
}

// ---------------------------------------------------------------- application and network messages (ais_apps.h)

const char* reportTime(double utc, char* b, size_t n) {
    const time_t t = (time_t)utc;
    struct tm tmv;
#ifdef _WIN32
    gmtime_s(&tmv, &t);
#else
    gmtime_r(&t, &tmv);
#endif
    strftime(b, n, "%H:%M:%S", &tmv);
    return b;
}

void drawAreaShape(ImDrawList* dl, const dect2::AisAreaShape& sh, ImU32 col) {
    if (sh.kind == 0 || sh.kind == 2) {
        const int n = 48;
        const bool sector = sh.kind == 2;
        double from = 0, to = 360;
        if (sector) { from = sh.leftDeg; to = sh.rightDeg; if (to <= from) to += 360; }
        const ImVec2 c = adsbmap::project(sh.lat, sh.lon);
        if (sh.radiusM <= 0) { dl->AddCircleFilled(c, 4 * gUi, col); return; }
        if (sector) dl->PathLineTo(c);
        for (int i = 0; i <= n; i++) {
            double la, lo;
            dect2::ais::aisOffset(sh.lat, sh.lon, from + (to - from) * i / n, sh.radiusM, la, lo);
            dl->PathLineTo(adsbmap::project(la, lo));
        }
        dl->PathStroke(col, sector ? ImDrawFlags_Closed : 0, 1.8f);
    } else if (sh.kind == 1) {
        double cla = sh.lat, clo = sh.lon, la, lo;
        const double e = sh.eastM, no = sh.northM;
        dect2::ais::aisOffset(sh.lat, sh.lon, sh.orientDeg + 90, e, la, lo); const ImVec2 b = adsbmap::project(la, lo);
        double la2, lo2; dect2::ais::aisOffset(la, lo, sh.orientDeg, no, la2, lo2); const ImVec2 c = adsbmap::project(la2, lo2);
        dect2::ais::aisOffset(cla, clo, sh.orientDeg, no, la, lo); const ImVec2 d = adsbmap::project(la, lo);
        const ImVec2 q = adsbmap::project(cla, clo);
        dl->AddQuad(q, b, c, d, col, 1.8f);
    } else if (sh.pts.size() >= 2) {
        for (size_t i = 0; i + 1 < sh.pts.size(); i++) dl->AddLine(adsbmap::project(sh.pts[i].lat, sh.pts[i].lon), adsbmap::project(sh.pts[i + 1].lat, sh.pts[i + 1].lon), col, 1.8f);
        if (sh.kind == 4) dl->AddLine(adsbmap::project(sh.pts.back().lat, sh.pts.back().lon), adsbmap::project(sh.pts[0].lat, sh.pts[0].lon), col, 1.8f);
    }
}

ImU32 reportColour(int category) {
    switch (category) {
    case dect2::AIS_APP_WEATHER: return IM_COL32(90, 190, 255, 235);
    case dect2::AIS_APP_WATER: return IM_COL32(60, 220, 200, 235);
    case dect2::AIS_APP_NOTICE: return IM_COL32(255, 120, 80, 235);
    case dect2::AIS_APP_TRAFFIC: return IM_COL32(250, 210, 90, 235);
    case dect2::AIS_APP_NETWORK: return IM_COL32(170, 170, 190, 180);
    default: return IM_COL32(230, 230, 230, 220);
    }
}

// the map: area notices, routes and the regions of channel management drawn, stations that report weather, water or signals marked
void reportsOverlay(App& a, ImDrawList* dl, ImVec2 p0, ImVec2 size, ImVec2 mouse, bool mouseIn) {
    for (const auto& r : a.rx.ais.apps) {
        const ImU32 col = reportColour(r.category);
        for (const auto& sh : r.shapes) drawAreaShape(dl, sh, col);
        if (!r.hasPos || r.category == dect2::AIS_APP_NETWORK) continue;
        const ImVec2 q = adsbmap::project(r.lat, r.lon);
        if (q.x < p0.x - 20 || q.y < p0.y - 20 || q.x > p0.x + size.x + 20 || q.y > p0.y + size.y + 20) continue;
        const float h = 6 * gUi;
        dl->AddTriangleFilled(ImVec2(q.x, q.y - h), ImVec2(q.x - h, q.y + h * 0.7f), ImVec2(q.x + h, q.y + h * 0.7f), col);
        if (mouseIn && std::hypot(q.x - mouse.x, q.y - mouse.y) < 10 * gUi) ImGui::SetTooltip("%s\n%s\n%s", tr(r.title.c_str()), r.summary.c_str(), mmsiText(r.mmsi).c_str());
    }
}

void reportsView(App& a) {
    const auto& apps = a.rx.ais.apps;
    static std::string note;
    static int filter = 0;
    static uint64_t selN = 0;
    resexp::Table x; x.cols = {"time_unix", "mmsi", "dest_mmsi", "message_type", "dac", "fi", "category", "title", "summary", "lat", "lon", "repeats", "fields"};
    for (const auto& r : apps) {
        std::string fs;
        for (const auto& f : r.fields) { if (!fs.empty()) fs += "; "; fs += f.key + "=" + f.value; }
        x.add({resexp::num(r.utc, 3), std::to_string(r.mmsi), r.destMmsi ? std::to_string(r.destMmsi) : "", std::to_string(r.type), r.dac >= 0 ? std::to_string(r.dac) : "", r.fi >= 0 ? std::to_string(r.fi) : "", dect2::aisAppCategoryText(r.category),
               r.title, r.summary, r.hasPos ? resexp::num(r.lat, 6) : "", r.hasPos ? resexp::num(r.lon, 6) : "", std::to_string(r.count), fs}, r.utc);
    }
    resexp::saveButton(x, "ais_reports", note, "svaisr");
    if (!note.empty()) { ImGui::SameLine(); ImGui::TextDisabled("%s", note.c_str()); }
    ImGui::SameLine();
    ImGui::Checkbox(tr("on the map"), &S.showReports);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(130 * gUi);
    static const char* const cats[9] = {"All", "Other", "Weather", "Water", "Area notice", "Text", "Ship", "Traffic", "Network"};
    if (ImGui::BeginCombo("##aisrf", tr(cats[filter]))) {
        for (int i = 0; i < 9; i++) if (ImGui::Selectable(tr(cats[i]), i == filter)) filter = i;
        ImGui::EndCombo();
    }
    const float H = ImGui::GetContentRegionAvail().y, W = ImGui::GetContentRegionAvail().x, rw = std::min(340.f * gUi, W * 0.4f);
    const dect2::AisAppRecord* sel = nullptr;
    ImGui::BeginChild("##aisrl", ImVec2(W - rw - 8 * gUi, H));
    if (ImGui::BeginTable("##aisrt", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_Borders, ImVec2(0, ImGui::GetContentRegionAvail().y))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn(tr("Time"), ImGuiTableColumnFlags_WidthFixed, 66 * gUi);
        ImGui::TableSetupColumn("MMSI", ImGuiTableColumnFlags_WidthFixed, 80 * gUi);
        ImGui::TableSetupColumn(tr("Kind"), 0, 1.f);
        ImGui::TableSetupColumn(tr("Content"), 0, 2.2f);
        ImGui::TableHeadersRow();
        for (auto it = apps.rbegin(); it != apps.rend(); ++it) {
            const auto& r = *it;
            if (filter && r.category != filter - 1) continue;
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            char b[16]; ImGui::PushID((int)r.n);
            if (ImGui::Selectable(reportTime(r.utc, b, sizeof b), selN == r.n, ImGuiSelectableFlags_SpanAllColumns)) selN = r.n;
            ImGui::PopID();
            ImGui::TableNextColumn(); ImGui::TextUnformatted(mmsiText(r.mmsi).c_str());
            ImGui::TableNextColumn(); ImGui::TextColored(ImColor(reportColour(r.category)), "%s", tr(r.title.c_str()));
            ImGui::TableNextColumn(); ImGui::TextUnformatted(r.summary.c_str());
            if (selN == r.n) sel = &r;
        }
        ImGui::EndTable();
    }
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("##aisrd", ImVec2(0, H), ImGuiChildFlags_Borders);
    if (!sel) { ImGui::PushTextWrapPos(0); ImGui::TextDisabled("%s", apps.empty() ? tr("nothing interpreted yet") : tr("click a row")); ImGui::PopTextWrapPos(); }
    else {
        ImGui::TextColored(pal::heading(), "%s", tr(sel->title.c_str()));
        ImGui::TextDisabled("%s  x %u", mmsiText(sel->mmsi).c_str(), sel->count);
        if (sel->dac >= 0) ImGui::TextDisabled("DAC %d, FI %d", sel->dac, sel->fi);
        if (sel->destMmsi) ImGui::TextDisabled("%s %09u", tr("to"), sel->destMmsi);
        if (sel->hasPos) ImGui::TextDisabled("%.5f, %.5f", sel->lat, sel->lon);
        ImGui::Separator();
        for (const auto& f : sel->fields) {
            ImGui::TextDisabled("%s", tr(f.key.c_str())); kvColumn(120 * gUi);
            ImGui::PushFont(a.mono, 0); ImGui::PushTextWrapPos(0); ImGui::TextUnformatted(f.value.c_str()); ImGui::PopTextWrapPos(); ImGui::PopFont();
        }
    }
    ImGui::EndChild();
}

// ---------------------------------------------------------------- the map

void mapView(App& a, ImVec2 size) {
    const dect2::AisTelemetry& t = a.rx.ais;
    const bool on = live(a);
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    if (S.mapFollow && on) {   // fit the stations that have a position, until the user moves the map
        double la0 = 90, la1 = -90, lo0 = 180, lo1 = -180; int n = 0;
        for (const auto& v : t.vessels) if (v.hasPos) { la0 = std::min(la0, v.lat); la1 = std::max(la1, v.lat); lo0 = std::min(lo0, v.lon); lo1 = std::max(lo1, v.lon); n++; }
        if (n) {
            S.map.lat = (la0 + la1) / 2; S.map.lon = (lo0 + lo1) / 2;
            const double span = std::max(0.005, std::max(lo1 - lo0, (la1 - la0) * 1.4));
            S.map.zoom = std::max(2, std::min(12, (int)std::floor(std::log2(0.7 * size.x * 360.0 / (256.0 * span)))));
        }
    }
    const double lat0 = S.map.lat, lon0 = S.map.lon; const int zoom0 = S.map.zoom;
    adsbmap::draw(S.map, size);
    if (S.map.lat != lat0 || S.map.lon != lon0 || S.map.zoom != zoom0) S.mapFollow = false;   // panned or zoomed (the wheel at the centre moves nothing)
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(p0, ImVec2(p0.x + size.x, p0.y + size.y), true);
    const ImVec2 mouse = ImGui::GetMousePos();
    const bool mouseIn = ImGui::IsMouseHoveringRect(p0, ImVec2(p0.x + size.x, p0.y + size.y));
    const AisVessel* hit = nullptr; float best = 16 * gUi;
    ImVec2 click; const bool clicked = adsbmap::clickedAt(click);
    if (on) {
        if (S.showReports) reportsOverlay(a, dl, p0, size, mouse, mouseIn);
        for (const auto& v : t.vessels) {   // tracks first, so the marks sit on top
            if (!aisUiFilter().matches(v)) continue;
            if (!v.hasPos || v.track.size() < 2) continue;
            ImVec2 prev = adsbmap::project(v.track[0].lat, v.track[0].lon);
            for (size_t i = 1; i < v.track.size(); i++) {
                const ImVec2 q = adsbmap::project(v.track[i].lat, v.track[i].lon);
                dl->AddLine(prev, q, vesselColour(v, 0.45f), 1.5f);
                prev = q;
            }
            dl->AddLine(prev, adsbmap::project(v.lat, v.lon), vesselColour(v, 0.45f), 1.5f);
        }
        for (const auto& v : t.vessels) {
            if (!v.hasPos || !aisUiFilter().matches(v)) continue;
            const ImVec2 q = adsbmap::project(v.lat, v.lon);
            if (q.x < p0.x - 40 || q.y < p0.y - 40 || q.x > p0.x + size.x + 40 || q.y > p0.y + size.y + 40) continue;
            const bool sel = v.mmsi == S.sel;
            drawMark(dl, v, q, sel);
            if (v.longRange) {   // long-range marker: a dashed ring (message 27 heard from this ship)
                const float rr = 11.f * gUi;
                for (int k = 0; k < 12; k += 2) { dl->PathArcTo(q, rr, k * (float)M_PI / 6, (k + 1) * (float)M_PI / 6, 4); dl->PathStroke(IM_COL32(245, 150, 60, 230), 0, 1.6f); }
            }
            if (mouseIn && std::hypot(q.x - mouse.x, q.y - mouse.y) < 10 * gUi) {
                const std::string c = countryLong(v.mmsi);
                ImGui::SetTooltip("%s\n%s  %s\n%s", nameOf(v).c_str(), mmsiText(v.mmsi).c_str(), tr(dect2::aisMmsiKindText(dect2::aisMmsiInfo(v.mmsi).kind)), c.c_str());
            }
            const bool hovered = S.labels == 1 && mouseIn && std::hypot(q.x - mouse.x, q.y - mouse.y) < 14 * gUi;   // labels off: the vessel under the pointer still names itself
            if (sel || hovered || S.labels == 2 || (S.labels == 0 && adsbmap::labelsAt(S.map.zoom, false))) {
                const std::string s = nameOf(v);
                const ImVec2 ts = ImGui::CalcTextSize(s.c_str());
                const ImVec2 lp(q.x + 12 * gUi, q.y - ts.y * 0.5f - 2 * gUi);
                dl->AddRectFilled(lp, ImVec2(lp.x + ts.x + 8 * gUi, lp.y + ts.y + 4 * gUi), IM_COL32(10, 12, 14, 210), 2.f);
                dl->AddRect(lp, ImVec2(lp.x + ts.x + 8 * gUi, lp.y + ts.y + 4 * gUi), sel ? IM_COL32(255, 255, 255, 200) : IM_COL32(60, 64, 68, 255), 2.f);
                dl->AddText(ImVec2(lp.x + 4 * gUi, lp.y + 2 * gUi), IM_COL32(235, 238, 240, 255), s.c_str());
            }
            const float d = std::hypot(q.x - click.x, q.y - click.y);
            if (clicked && d < best) { best = d; hit = &v; }
        }
    }
    if (clicked) S.sel = hit ? hit->mmsi : 0;
    dl->PopClipRect();
    ImGui::SetCursorScreenPos(ImVec2(p0.x + 8 * gUi, p0.y + 8 * gUi));
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.06f, 0.07f, 0.08f, 0.85f));
    if (ImGui::Button("+", ImVec2(26 * gUi, 0))) { S.map.zoom = std::min(adsbmap::kMaxZoom, S.map.zoom + 1); S.mapFollow = false; } if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Zoom in"));
    ImGui::SameLine(0, 2 * gUi);
    if (ImGui::Button("-", ImVec2(26 * gUi, 0))) { S.map.zoom = std::max(adsbmap::kMinZoom, S.map.zoom - 1); S.mapFollow = false; } if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Zoom out"));
    ImGui::SameLine(0, 6 * gUi);
    if (ImGui::Button(tr("fit"))) S.mapFollow = true;
    ImGui::SameLine(0, 6 * gUi);
    {   // the name / MMSI boxes beside the vessels: crowded harbours want them off
        static const char* kLab[] = {"labels: zoomed in", "labels: off", "labels: all"};
        if (ImGui::Button(tr(kLab[S.labels]))) { S.labels = (S.labels + 1) % 3; plat::prefs().setI("aisLabels", S.labels); plat::prefs().flush(); }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Name or MMSI boxes on the map. Zoomed in: from zoom 10 on. Off: only the selected vessel and the one under the pointer. All: every vessel. Click to change."));
    }
    ImGui::PopStyleColor();
    ImGui::SameLine(0, 6 * gUi);
    adsbmap::tileControls("never the position itself");
    plat::prefs().setI("aisZoom", S.map.zoom);
    int withPos = 0;
    if (on) for (const auto& v : t.vessels) if (v.hasPos) withPos++;
    ImGui::SetCursorScreenPos(ImVec2(p0.x + 8 * gUi, p0.y + size.y - ImGui::GetTextLineHeight() - 6 * gUi));
    if (!on) adsbmap::legend(size.x, "start the receiver");
    else if (!withPos) adsbmap::legend(size.x, "no positions yet");
    else if (t.longRangeVessels) adsbmap::legend(size.x, "%d of %u stations with a position; %u long range (dashed ring, message 27)", withPos, t.vesselCount, t.longRangeVessels);
    else adsbmap::legend(size.x, "%d of %u stations with a position", withPos, t.vesselCount);
    ImGui::SetCursorScreenPos(ImVec2(p0.x, p0.y + size.y));
    ImGui::Dummy(ImVec2(0, 0));   // an item after SetCursorScreenPos: ImGui otherwise reports "extend window/parent boundaries"
}

// ---------------------------------------------------------------- the table

void vesselTable(App& a, bool compact) {
    const dect2::AisTelemetry& t = a.rx.ais;
    aisFilterBar(a);
    if (aisUiFilter().active()) { ImGui::SameLine(); ImGui::TextDisabled("%s", tr("some stations are hidden")); }
    const int cols = compact ? 3 : 9;
    if (!compact) {
        static std::string note;
        resexp::Table x; x.cols = {"time", "frequency_hz", "mode", "name", "mmsi", "type", "sog_kn", "lat", "lon", "heard_s_ago", "channel", "long_range", "received_unix", "country_iso", "mmsi_type"};
        const std::string now = resexp::stamp();
        for (const auto& v : t.vessels)
            x.add({now, resexp::num(dect2::aisChannelHz(dect2::aisChannelIndex(v.channel)), 0), "AIS", nameOf(v), std::to_string(v.mmsi), v.shipType >= 0 ? dect2::aisShipTypeText(v.shipType) : dect2::aisClassText(v.cls),
                   v.sog >= 0 ? resexp::num(v.sog, 1) : "", v.hasPos ? resexp::num(v.lat, 6) : "", v.hasPos ? resexp::num(v.lon, 6) : "", resexp::num(v.ageSec, 0), chLabel(v.channel),
                   v.longRange ? "1" : "0", v.lastUtc > 0 ? resexp::num(v.lastUtc, 3) : "", dect2::aisMmsiInfo(v.mmsi).iso, dect2::aisMmsiKindText(dect2::aisMmsiInfo(v.mmsi).kind)}, v.lastUtc);
        resexp::saveButton(x, "ais", note, "svais");
        {
            static std::string tnote;
            ImGui::SameLine();
            const char* tip = tr("Every vessel with a position as a point and every track as a line, for Google Earth (KML) or a GPS app (GPX)");
            const int r1 = kit::exportButton(tr("Tracks KML..."), tip, "ais-tracks", ".kml", [&] { const auto g = dect2::xport::aisGeo(t.vessels); return dect2::xport::toKml(g.points, g.tracks, "AIS"); }, tnote);
            ImGui::SameLine();
            const int r2 = kit::exportButton(tr("Tracks GPX..."), tip, "ais-tracks", ".gpx", [&] { const auto g = dect2::xport::aisGeo(t.vessels); return dect2::xport::toGpx(g.points, g.tracks, "AIS"); }, tnote);
            if (r1 < 0 || r2 < 0) DIAG(481201, "The AIS tracks file could not be written (%s).", tnote.c_str());
            if (!tnote.empty()) note = tnote;
        }
        if (!note.empty()) { ImGui::SameLine(); ImGui::TextDisabled("%s", note.c_str()); }
    }
    ImGuiTableFlags fl = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_Sortable;
    if (!ImGui::BeginTable(compact ? "##ais_s" : "##ais_f", cols, fl, ImVec2(0, ImGui::GetContentRegionAvail().y))) return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch, 0, 0);
    if (!compact) { ImGui::TableSetupColumn("MMSI", 0, 0, 1); ImGui::TableSetupColumn(tr("Flag"), 0, 0, 7); ImGui::TableSetupColumn(tr("MMSI type"), 0, 0, 8); ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthStretch, 0, 2); }
    ImGui::TableSetupColumn("SOG kn", 0, 0, 3);
    ImGui::TableSetupColumn("Heard", ImGuiTableColumnFlags_DefaultSort, 0, 4);
    if (!compact) { ImGui::TableSetupColumn("Pos", 0, 0, 5); ImGui::TableSetupColumn("Ch", 0, 0, 6); }
    ImGui::TableHeadersRow();
    if (ImGuiTableSortSpecs* sp = ImGui::TableGetSortSpecs()) {
        if (sp->SpecsCount > 0) { S.sortCol = (int)sp->Specs[0].ColumnUserID; S.sortDir = sp->Specs[0].SortDirection == ImGuiSortDirection_Descending ? -1 : 1; }
    }
    std::vector<const AisVessel*> rows;
    const dect2::AisFilter& flt = aisUiFilter();
    for (const auto& v : t.vessels) if (flt.matches(v)) rows.push_back(&v);
    auto key = [&](const AisVessel* x, const AisVessel* y) -> int {
        switch (S.sortCol) {
        case 0: return strcasecmp(nameOf(*x).c_str(), nameOf(*y).c_str());
        case 1: return x->mmsi < y->mmsi ? -1 : x->mmsi > y->mmsi;
        case 2: return x->shipType < y->shipType ? -1 : x->shipType > y->shipType;
        case 3: return x->sog < y->sog ? -1 : x->sog > y->sog;
        case 4: return x->ageSec < y->ageSec ? -1 : x->ageSec > y->ageSec;
        case 5: return (int)x->hasPos - (int)y->hasPos;
        case 7: return strcmp(flagText(x->mmsi).c_str(), flagText(y->mmsi).c_str());
        case 8: return dect2::aisMmsiInfo(x->mmsi).kind - dect2::aisMmsiInfo(y->mmsi).kind;
        default: return x->channel < y->channel ? -1 : x->channel > y->channel;
        }
    };
    std::stable_sort(rows.begin(), rows.end(), [&](const AisVessel* x, const AisVessel* y) { return key(x, y) * S.sortDir < 0; });
    for (const AisVessel* v : rows) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::PushID((int)v->mmsi);
        const std::string nm = nameOf(*v);
        const ImVec2 c = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(c.x + 4 * gUi, c.y + ImGui::GetTextLineHeight() * 0.5f), 3.f * gUi, vesselColour(*v));
        ImGui::SetCursorScreenPos(ImVec2(c.x + 12 * gUi, c.y));
        if (ImGui::Selectable(nm.c_str(), v->mmsi == S.sel, ImGuiSelectableFlags_SpanAllColumns)) S.sel = v->mmsi;
        if (ImGui::BeginPopupContextItem()) { photolinks::shipMenuItems(v->mmsi, v->imo, v->name); ImGui::EndPopup(); }
        ImGui::PopID();
        char b[32];
        if (!compact) {
            ImGui::TableNextColumn(); ImGui::TextUnformatted(mmsiText(v->mmsi).c_str());
            ImGui::TableNextColumn(); ImGui::TextUnformatted(flagText(v->mmsi).c_str());
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", countryLong(v->mmsi).c_str());
            ImGui::TableNextColumn(); ImGui::TextUnformatted(tr(dect2::aisMmsiKindText(dect2::aisMmsiInfo(v->mmsi).kind)));
            ImGui::TableNextColumn();
            if (v->shipType >= 0) ImGui::TextUnformatted(dect2::aisShipTypeText(v->shipType)); else ImGui::TextDisabled("%s", dect2::aisClassText(v->cls));
        }
        ImGui::TableNextColumn();
        if (v->sog >= 0) ImGui::Text("%.1f", v->sog); else ImGui::TextDisabled("-");
        ImGui::TableNextColumn(); ImGui::TextUnformatted(ageText(v->ageSec).c_str());
        if (!compact) {
            ImGui::TableNextColumn();
            if (v->hasPos && v->lrPosition) ImGui::TextColored(ImVec4(0.96f, 0.6f, 0.25f, 1), "LR"); else ImGui::TextUnformatted(v->hasPos ? "yes" : "-");
            if (v->longRange && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", "sends message 27 (long-range AIS)");
            ImGui::TableNextColumn(); snprintf(b, sizeof b, "%s", chLabel(v->channel)); ImGui::TextUnformatted(b);
        }
    }
    ImGui::EndTable();
}

// ---------------------------------------------------------------- counters and the log

void counters(App& a) {
    const dect2::AisTelemetry& t = a.rx.ais;
    int chs[4], nc = 0;
    for (int c = 0; c < 4; c++) if ((t.channelMask >> c & 1) || t.channelOk[c]) chs[nc++] = c;
    if (!nc) { chs[0] = 0; chs[1] = 1; nc = 2; }
    if (ImGui::BeginTable("##ais_cnt", nc + 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit, ImVec2(0, ImGui::GetContentRegionAvail().y))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthStretch);
        static const char* const hd[4] = {"AIS 1", "AIS 2", "Ch 75", "Ch 76"};
        for (int i = 0; i < nc; i++) ImGui::TableSetupColumn(hd[chs[i]]);
        ImGui::TableSetupColumn("Total");
        ImGui::TableHeadersRow();
        for (int k = 1; k <= 32; k++) {
            const int ty = k == 32 ? 0 : k;
            if (ty >= 28) continue;
            uint64_t tot = 0;
            for (int i = 0; i < nc; i++) tot += t.typeCount[chs[i]][ty];
            if (!tot) continue;
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            if (ty) ImGui::Text("%d  %s", ty, msgName(ty)); else ImGui::TextUnformatted("28 and up");
            for (int i = 0; i < nc; i++) { ImGui::TableNextColumn(); ImGui::Text("%llu", (unsigned long long)t.typeCount[chs[i]][ty]); }
            ImGui::TableNextColumn(); ImGui::Text("%llu", (unsigned long long)tot);
        }
        ImGui::EndTable();
    }
}

void channelStats(App& a) {
    const dect2::AisTelemetry& t = a.rx.ais;
    if (ImGui::BeginTable("##ais_ch", 7, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupColumn("Channel", ImGuiTableColumnFlags_WidthStretch); ImGui::TableSetupColumn("MHz"); ImGui::TableSetupColumn("Good");
        ImGui::TableSetupColumn("Bad"); ImGui::TableSetupColumn("per min"); ImGui::TableSetupColumn("Level dBFS"); ImGui::TableSetupColumn("Noise dBFS");
        ImGui::TableHeadersRow();
        for (int c = 0; c < 4; c++) {
            if (!(t.channelMask >> c & 1) && !t.channelOk[c]) continue;   // a pair the capture does not hold
            ImGui::TableNextRow();
            ImGui::TableNextColumn(); ImGui::PushTextWrapPos(0); ImGui::TextUnformatted(dect2::aisChannelName(c)); ImGui::PopTextWrapPos();   // the stretched column of a narrow table wraps
            ImGui::TableNextColumn(); ImGui::Text("%.3f", dect2::aisChannelHz(c) / 1e6);
            ImGui::TableNextColumn(); ImGui::Text("%llu", (unsigned long long)t.channelOk[c]);
            ImGui::TableNextColumn(); ImGui::Text("%llu", (unsigned long long)t.channelBad[c]);
            ImGui::TableNextColumn(); ImGui::Text("%.1f", t.burstsPerMin[c]);
            ImGui::TableNextColumn(); ImGui::Text("%.1f", t.levelDbfs[c]);
            ImGui::TableNextColumn(); ImGui::Text("%.1f", t.noiseDbfs[c]);
        }
        ImGui::EndTable();
    }
}

void nmeaView(App& a) {
    const dect2::AisTelemetry& t = a.rx.ais;
    if (ImGui::SmallButton("copy all")) {
        std::string all;
        for (const auto& s : t.nmea) { all += s; all += '\n'; }
        ImGui::SetClipboardText(all.c_str());
    }
    ImGui::SameLine();
    ImGui::Checkbox("follow", &S.nmeaScroll);
    ImGui::SameLine();
    ImGui::TextDisabled("the last %zu good messages", t.nmea.size());
    {   // the NMEA 0183 UDP feed (Settings > Data feeds) right here: chart programs (OpenCPN, OpenSeaMap ...) read it
        bool on = a.feeds.on[dect2::kFeedAis];
        bool ch = ImGui::Checkbox(tr("Send to chart app (UDP)"), &on);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Sends every AIS sentence as NMEA 0183 (!AIVDM) over UDP, for chart programs. Most use 127.0.0.1 and the port they listen on (for example 10110 or 2947)."));
        ImGui::SameLine();
        char host[64]; std::snprintf(host, sizeof host, "%s", a.feeds.aisHost.c_str());
        ImGui::SetNextItemWidth(110 * gUi);
        if (ImGui::InputText("##aisudphost", host, sizeof host, ImGuiInputTextFlags_CharsNoBlank)) { a.feeds.aisHost = host; ch = true; }
        ImGui::SameLine();
        int port = a.feeds.aisPort;
        ImGui::SetNextItemWidth(80 * gUi);
        if (ImGui::InputInt("##aisudpport", &port, 0, 0) && port > 0 && port < 65536) { a.feeds.aisPort = port; ch = true; }
        if (ch) { a.feeds.on[dect2::kFeedAis] = on; dect2::Feeds::get().configure(a.feeds); savePrefs(a); }
    }
    ImGui::BeginChild("##ais_nmea", ImVec2(0, 0), ImGuiChildFlags_Borders);
    ImGui::PushFont(a.mono, 0);
    for (const auto& s : t.nmea) ImGui::TextUnformatted(s.c_str());
    ImGui::PopFont();
    if (t.nmea.empty()) { ImGui::PushTextWrapPos(0); ImGui::TextDisabled("nothing decoded yet"); ImGui::PopTextWrapPos(); }
    if (S.nmeaScroll && ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 4) ImGui::SetScrollHereY(1.f);
    ImGui::EndChild();
}

// ---------------------------------------------------------------- the hooks

void tab(App& a) {
    loadState();
    kit::modeHeader({14, "AIS", live(a) ? 1 : a.engine.running() ? 2 : 0, -1000.f, a.freqMhz * 1e6});
    kit::modeNav("aisv", S.view, {{tr("Live"), 1}, {tr("Tracks"), 6}, {tr("Map"), 0}, {tr("Log"), 2, true}, {tr("NMEA"), 3, true}, {tr("Range"), 4, true}, {tr("Satellite"), 5, true}, {tr("Alerts"), 7, true}, {tr("Reports"), 8, true}, {tr("History"), 9, true}, {tr("Arrivals"), 10, true}});
    const bool on = live(a);
    const float W = ImGui::GetContentRegionAvail().x, H = ImGui::GetContentRegionAvail().y;
    if (S.view == 2) {
        if (on) { channelStats(a); ImGui::Spacing(); }
        counters(a);
        return;
    }
    if (S.view == 3) { nmeaView(a); return; }
    if (S.view == 4) { d40AisRangeCard(a.rx.ais); rangeView(S.range, ImGui::GetContentRegionAvail(), 0.5399568, "nm", "ais", receiverLocationSet()); return; }
    if (S.view == 5) { aisSatPanel(a); return; }
    if (S.view == 6) { kit::sessionItems(14, 3, "ais"); return; }
    if (S.view == 7) { aisAlertsPanel(a); return; }
    if (S.view == 8) { reportsView(a); return; }
    if (S.view == 9) { aisSeenView(a); return; }
    if (S.view == 10) { aisArrivalsView(a); return; }
    const float cw = std::min(320.f * gUi, W * 0.34f);
    ImGui::BeginChild("##ais_l", ImVec2(W - cw - 8 * gUi, H));
    if (S.view == 0) {
        aisFilterBar(a);
        if (aisUiFilter().active()) { ImGui::SameLine(); ImGui::TextDisabled("%s", tr("some stations are hidden")); }
        mapView(a, ImGui::GetContentRegionAvail());
    }
    else vesselTable(a, false);
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("##ais_r", ImVec2(0, H));
    detail(a);
    ImGui::EndChild();
}

void list(App& a) {
    loadState();
    if (!live(a)) { { ImGui::PushTextWrapPos(0); ImGui::TextDisabled("%s", a.engine.running() ? tr("starting") : tr("start the receiver to see vessels")); ImGui::PopTextWrapPos(); } return; }
    if (resultsClearButton("ais")) a.engine.ais().clearResults();
    ImGui::TextDisabled(tr("%u stations"), a.rx.ais.vesselCount);
    vesselTable(a, true);
}

void receiver(App& a) {
    const dect2::AisTelemetry& t = a.rx.ais;
    if (!live(a)) { ImGui::TextDisabled("%s", a.engine.running() ? tr("starting") : tr("stopped")); return; }
    auto kv = [&](const char* k, const char* fmt, auto... v) { ImGui::TextDisabled("%s", tr(k)); kvColumn(130 * gUi); ImGui::PushFont(a.mono, 0); ImGui::PushTextWrapPos(0); ImGui::Text(fmt, v...); ImGui::PopTextWrapPos(); ImGui::PopFont(); };
    kv("state", "%s", t.state == 0 ? tr("searching") : t.state == 1 ? tr("signal, no good message") : tr("decoding"));
    kv("messages", tr("%llu good, %llu failed the CRC"), (unsigned long long)t.blocksOk, (unsigned long long)t.blocksBad);
    kv("bursts", tr("%llu detected"), (unsigned long long)t.bursts);
    kv("signal", tr("%.1f dB in 48 kHz, carrier error %+.0f Hz"), t.snrDb, t.cfoHz);
    if (t.satellite) kv("satellite mode", tr("Doppler %+.0f Hz (%+.1f Hz/s); %llu recovered, %llu after cancelling"), t.dopplerHz[0], t.dopplerRateHzS[0],
                        (unsigned long long)t.recovered, (unsigned long long)t.cancelled);
    if (t.longRangeVessels) kv("long range", tr("%u ships sent message 27"), t.longRangeVessels);
    kv("stations", tr("%u in the table"), t.vesselCount);
    kv("signal time", "%.1f s", t.timeSec);
    ImGui::Spacing();
    channelStats(a);
    ImGui::Spacing();
    ImGui::TextDisabled("Messages by type");
    counters(a);
}

// every frame while AIS is selected: the positions heard, for the range plot (from the receiver position)
// the station filter: only the stations of one kind are listed (AisReceiver::setStationView)
struct StationKind { const char* name; uint32_t classMask; bool devicesOnly; };
const StationKind kKinds[] = {{"every station", 0, false}, {"Class A vessels", 1u << dect2::AIS_CLASS_A, false}, {"Class B vessels", 1u << dect2::AIS_CLASS_B, false},
                              {"base stations", 1u << dect2::AIS_CLASS_BASE, false}, {"aids to navigation (AtoN)", 1u << dect2::AIS_CLASS_ATON, false},
                              {"search and rescue aircraft", 1u << dect2::AIS_CLASS_SAR, false}, {"AIS-SART, MOB and EPIRB-AIS", 0, true}};
constexpr int kNumKinds = (int)(sizeof kKinds / sizeof *kKinds);
int& kindFilter() { static int v = std::clamp((int)plat::prefs().getI("aisKindFilter", 0), 0, kNumKinds - 1); return v; }
void pushKindFilter(App& a) { const StationKind& k = kKinds[kindFilter()]; a.engine.ais().setStationView(k.classMask, k.devicesOnly); }   // every frame (atomic stores): each receiver gets it

void tick(App& a) {
    pushKindFilter(a);
    aisSatTick(a);
    aisAlertsTick(a);
    aisSeenTick(a);
    if (!live(a) || a.rx.seq == S.rangeSeq) return;
    S.rangeSeq = a.rx.seq;
    double lat, lon;
    receiverLocation(lat, lon);
    rangeSetStation(S.range, lat, lon);
    for (const auto& v : a.rx.ais.vessels) if (v.hasPos) rangeFeed(S.range, v.lat, v.lon);
    d40AisFeed(a.rx.ais, lat, lon);   // 4.0: coverage by bearing (app/d40)
}

void tuner(App& a, bool& retune) { aisChannelControls(a, retune); }

void decoder(App& a, bool&) {
    ImGui::TextDisabled("SHOW"); ImGui::SameLine(0, 5 * gUi);
    ImGui::SetNextItemWidth(std::min(200 * gUi, ImGui::GetContentRegionAvail().x));
    if (ImGui::BeginCombo("##aiskind", kKinds[kindFilter()].name)) {
        for (int i = 0; i < kNumKinds; i++) if (ImGui::Selectable(kKinds[i].name, i == kindFilter())) { kindFilter() = i; plat::prefs().setI("aisKindFilter", i); pushKindFilter(a); }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("List the stations of one kind only (their messages, alerts and sentences too). Every station is still decoded.");
}

void summary(const App& a, std::string& l1, std::string& l2) {
    l1 = "AIS";
    if (live(a)) l2 = dect2::aisSummary(a.rx.ais);
}

} // namespace

// Simple view: the map with the filter bar and the vessel table side by side; the readout of a picked vessel as a third pane
static void command(App& a) {
    loadState();
    kit::modeHeader({14, "AIS", live(a) ? 1 : a.engine.running() ? 2 : 0, -1000.f, a.freqMhz * 1e6});
    modepanel::panes({{"##aiscmdm", tr("Map"), [&a] { mapView(a, ImGui::GetContentRegionAvail()); }, 1.4f, 280.f},
                      {"##aiscmdt", tr("Vessels"), [&a] { vesselTable(a, ImGui::GetContentRegionAvail().x < 560 * gUi); }, 1.f, 240.f},
                      {"##aiscmdd", tr("Selected"), [&a] { detail(a); }, 0.8f, 200.f}}, 300.f);
}

extern const ModeUi kAisUi;
const ModeUi kAisUi = {
    .sideTitle = "VESSELS",
    .tabName = "Vessels",
    .tabIcon = Ic::Compass,
    .tab = tab,
    .receiver = receiver,
    .list = list,
    .summary = summary,
    .tuner = tuner,
    .decoder = decoder,
    .tick = tick,
    .command = command,
};
