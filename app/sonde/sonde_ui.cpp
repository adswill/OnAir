// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Radiosonde screens: the map with every sonde's track and a balloon marker, the table of sondes heard, the detail of the selected one
// (all fields, altitude and temperature plots, calibration progress), the carriers the search found in the band, and the test signal options.
#include "dect2/sonde/sonde_profile.h"
#include <fstream>
#include <filesystem>
#include "dect2/sonde/sonde_flight.h"
#include "app.h"
#include "dect2/common/diag.h"
#include "map/my_location.h"
#include "ui/kit/export.h"
#include "ui/kit/mode_panel.h"
#include "ui/kit/session_list.h"
#include "ui/kit/mode_frame.h"
#include "dect2/export/mode_exports.h"
#include "dect2/sonde/sonde_land.h"
#include "dect2/sonde/sonde_course.h"
#include "dect2/sonde/sonde_map_overlay.h"
#include "dect2/sonde/sonde_predict.h"
#include "dect2/geo/maidenhead.h"
#include "../adsb/adsb_map.h"
#include "dect2/sonde/sonde_tel.h"
#include "dect2/ease/ease.h"
#include <ctime>
#include <algorithm>
#include <cmath>
void sondeSitesTick(App& a, bool live);   // sonde_sites_ui.cpp
void sondeSitesView(App& a);
void sondeSitesDraw(App& a, ImDrawList* dl, ImVec2 p0, ImVec2 size, int zoom);
void sondeChaseControls(App& a);   // sonde_chase_ui.cpp
void sondeNmeaControls();           // sonde_nmea_ui.cpp: the selected sonde as NMEA to a serial port, TCP or UDP
void sondeNmeaTick(const dect2::SondeInfo* sel);
void sondeLiveKmlControls(const dect2::SondeInfo* s);   // sonde_live_ui.cpp: the live Google Earth KML of the selected sonde
void sondeLiveKmlTick(const dect2::SondeInfo* sel);
bool sondePredictedCourse(const dect2::SondeInfo& s, std::vector<dect2::sondecourse::Point>& out);   // the predicted rest of the flight, for the live KML and the NMEA course
// sonde_predict_ui.cpp: the landing prediction 4.0
bool sondeSmoothedVSpeed(const dect2::SondeInfo& s, double& v);   // the climb / fall rate averaged over the landing-average window
const dect2::SondePrediction* sondePredict40(const dect2::SondeInfo& s, bool selected, const dect2::tawhiri::Result* tw);
bool sondePredict40On();
void sondePredict40Draw(ImDrawList* dl, const dect2::SondePrediction& p);
void sondePredict40Advanced();
void sondePredict40Network();

namespace {

using dect2::SondeInfo;
using dect2::SondeTelemetry;

struct State {
    bool loaded = false;
    int viewMode = 0;                  // 0 map, 1 table
    adsbmap::View map;
    bool mapFollow = true;             // the map follows the selected sonde until the user drags it
    std::string sel;                   // serial of the selected sonde ("" = the most recently heard)
    double pushedCenter = 0;
    uint64_t lastSeq = 0;
    bool autoStart = false;            // start by itself at the next launch window (off until ticked)
    int64_t autoFired = 0;             // the last window that used its start
    bool predOnline = false;           // 4.0: the Tawhiri flight prediction of the selected sonde (off until ticked: it asks the SondeHub predictor)
    std::string predOnceSerial;        // "Predict online now": this sonde's prediction is drawn once, without the tick box
    bool predAskNow = false;           // the button was pressed: ask now, whatever the minimum gap
    float predBurstKm = 30.f, predDescent = 5.f;
    std::string selShown;              // the serial selected() returned last (the one with the ensemble)
};
State S;
dect2::SondePredictor& predictor() { static dect2::SondePredictor* p = new dect2::SondePredictor(); return *p; }

// standard 14 is the engine's activeStandard for radiosondes
bool live(const App& a) { return a.rx.standard == 14; }

// the type filter: only the sondes of one type are listed (SondeReceiver::setKindMask; uploads still see every sonde)
const char* const kTypeNames[] = {"every type", "Vaisala RS41", "Vaisala RS92", "Graw DFM", "Meteomodem M10", "Meteomodem M20", "Lockheed Martin LMS6", "InterMet iMet-4", "InterMet iMet-54", "Russian MRZ", "Meisei iMS-100", "Chinese GTH (HT03G, GTH3, GTH6)"};
int& typeFilter() { static int v = std::clamp((int)plat::prefs().getI("sondeTypeFilter", 0), 0, 11); return v; }   // SondeKind, 0 every type
void pushTypeFilter(App& a) { const int k = typeFilter(); a.engine.sonde().setKindMask(k ? 1u << k : 0u); }   // every frame (an atomic store): each receiver gets it

void loadState() {
    if (S.loaded) return;
    S.loaded = true;
    plat::Prefs& d = plat::prefs();
    S.map.zoom = (int)d.getI("sondeZoom", 8);
    S.autoStart = d.getB("sondeAutoStart", false);
    S.autoFired = (int64_t)d.getD("sondeAutoFired", 0);
    S.predOnline = d.getB("sondePredOnline", false);
    S.predBurstKm = (float)d.getD("sondePredBurstKm", 30.0);
    S.predDescent = (float)d.getD("sondePredDescent", 5.0);
}

// the online prediction (Tawhiri through SondeHub) of the selected sonde: dotted, with the burst and the landing, marked "prediction"
void predictionDraw(ImDrawList* dl, const SondeInfo* sel, float mapW, ImVec2 p0, ImVec2 size) {
    const bool once = sel && !S.predOnceSerial.empty() && sel->serial == S.predOnceSerial;
    if ((!S.predOnline && !once) || !sel || !sel->hasPos) return;
    const double now = (double)time(nullptr);
    dect2::tawhiri::Request rq;
    std::string why;
    dect2::SondeInfo avg = *sel;   // the climb / fall rate averaged over the landing-average window, not the instantaneous one
    { double v; if (sondeSmoothedVSpeed(*sel, v)) avg.vSpeed = v; }
    if (dect2::tawhiri::requestFor(avg, S.predBurstKm * 1000.0, S.predDescent, now, rq, &why)) {
        predictor().minGapS = rq.descending && rq.altM < 3000 ? 15 : 60;   // low and falling: the landing point matters, ask every 15 s
        if (S.predOnline) predictor().request(sel->serial, rq, ImGui::GetTime());
        else if (S.predAskNow) { predictor().minGapS = 0; predictor().request(sel->serial, rq, ImGui::GetTime()); S.predAskNow = false; }
    } else S.predAskNow = false;
    dect2::tawhiri::Result r; double made = 0;
    std::string note;
    if (predictor().result(sel->serial, r, made) && r.ok) {
        const ImU32 col = IM_COL32(255, 200, 80, 230);
        ImVec2 prev = adsbmap::project(r.path.front().lat, r.path.front().lon);
        float off = 0;
        for (size_t i = 1; i < r.path.size(); i++) {   // dots every 7 px along the path
            const ImVec2 q = adsbmap::project(r.path[i].lat, r.path[i].lon);
            const float len = std::hypot(q.x - prev.x, q.y - prev.y);
            float u = off;
            for (; u < len; u += 7 * gUi) dl->AddCircleFilled(ImVec2(prev.x + (q.x - prev.x) * u / len, prev.y + (q.y - prev.y) * u / len), 1.6f * gUi, col, 6);
            off = u - len;
            prev = q;
        }
        if (r.hasBurst && !rq.descending) {
            const ImVec2 b = adsbmap::project(r.burst.lat, r.burst.lon);
            dl->AddCircle(b, 6 * gUi, col, 16, 1.8f * gUi);
            char t[64]; snprintf(t, sizeof t, "predicted burst %.1f km", r.burst.altM / 1000.0);
            adsbmap::mapLabel(dl, ImVec2(b.x + 8 * gUi, b.y - 7 * gUi), col, t);
        }
        const ImVec2 e = adsbmap::project(r.landing.lat, r.landing.lon);
        const float k = 7 * gUi;
        dl->AddLine(ImVec2(e.x - k, e.y - k), ImVec2(e.x + k, e.y + k), col, 2.4f * gUi);
        dl->AddLine(ImVec2(e.x - k, e.y + k), ImVec2(e.x + k, e.y - k), col, 2.4f * gUi);
        struct tm l; const time_t lt = (time_t)r.landing.unixT; l = *localtime(&lt);
        char t[96]; snprintf(t, sizeof t, "predicted landing %02d:%02d (%.4f, %.4f)", l.tm_hour, l.tm_min, r.landing.lat, r.landing.lon);
        adsbmap::mapLabel(dl, ImVec2(e.x + 9 * gUi, e.y - 7 * gUi), col, t);
        char n[160]; snprintf(n, sizeof n, "Prediction (Tawhiri, SondeHub predictor), %.0f s old: a forecast from wind models, not a measurement", ImGui::GetTime() - made);
        note = n;
        if (!predictor().note().empty()) note += " | newest answer not used: " + predictor().note();
    } else if (r.ok == false && !r.error.empty()) note = "Prediction: " + r.error;
    else note = predictor().busy() ? "Prediction: asking the SondeHub predictor" : "Prediction: " + why;
    if (!note.empty()) {
        (void)mapW;
        dl->AddText(ImVec2(p0.x + 8 * gUi, p0.y + size.y - 2.4f * ImGui::GetTextLineHeight() - 6 * gUi), IM_COL32(255, 200, 80, 230), note.c_str());
    }
}

// landing prediction with the descent smoothed over the user's averaging window (Advanced, 0 to 60 s; 0 is the instantaneous velocity)
float avgWindowS() { return std::min(60.f, std::max(0.f, (float)plat::prefs().getD("sondeAvgS", 10.0))); }
dect2::SondeLanding landing(const SondeInfo& s) {
    if (sondePredict40On()) {   // 4.0: ascent winds, fitted fall rate, drift filter, terrain, forecast (sonde_predict_ui.cpp)
        dect2::tawhiri::Result tw; double made = 0;
        const bool haveTw = S.predOnline && predictor().result(s.serial, tw, made) && tw.ok;
        const dect2::SondePrediction* p = sondePredict40(s, s.serial == S.selShown, haveTw ? &tw : nullptr);
        return p ? p->legacy() : dect2::SondeLanding();
    }
    dect2::SondeLandOpts o; o.windowS = avgWindowS();
    static const std::vector<dect2::SondeTrackPoint> none;
    return dect2::predictSondeLandingTrack(s.trackIncluded ? s.track : none, s.lat, s.lon, s.altM, s.vSpeed, s.hSpeed, s.headingDeg, o);
}

ImU32 typeColour(int kind, float alpha = 1.f) {
    static const float c[7][3] = {{0.7f, 0.7f, 0.7f}, {0.40f, 0.70f, 0.95f}, {0.55f, 0.85f, 0.50f}, {0.95f, 0.75f, 0.30f}, {0.92f, 0.45f, 0.40f}, {0.80f, 0.55f, 0.90f}, {0.45f, 0.85f, 0.85f}};
    const int k = kind >= 0 && kind < 7 ? kind : 0;
    return IM_COL32((int)(255 * c[k][0]), (int)(255 * c[k][1]), (int)(255 * c[k][2]), (int)(255 * alpha));
}

// the selected sonde, or the most recently heard one when nothing is chosen (or the chosen one is gone)
const SondeInfo* selected(const SondeTelemetry& t) {
    for (const auto& s : t.sondes) if (s.serial == S.sel) { S.selShown = s.serial; return &s; }
    if (!t.sondes.empty()) S.selShown = t.sondes.front().serial;
    return t.sondes.empty() ? nullptr : &t.sondes.front();
}

// Sounding view (3.9, docs/SMART5-avia-3.9.md): the ascent cut into 500 m layers (wind from the drift, temperature, lapse rate), the
// tropopause, freezing level and burst, and while still climbing a landing point from the measured winds and an assumed burst height.
void soundingView(App& a) {
    const SondeInfo* s = selected(a.rx.sonde);
    if (!s) { ImGui::TextDisabled("%s", tr("no sonde yet")); return; }
    if (!s->trackIncluded || s->track.size() < 4) { ImGui::TextDisabled("%s", tr("waiting for the track")); return; }
    const dect2::SondeSounding snd = dect2::sondeSounding(s->track);
    ImGui::Text("%s %s", s->type.c_str(), s->serial.c_str());
    if (snd.ascentMs > 0) { ImGui::SameLine(0, 16 * gUi); ImGui::Text("%s %.1f m/s", tr("climb"), snd.ascentMs); }
    if (snd.hasTropo) { ImGui::SameLine(0, 16 * gUi); ImGui::Text("%s %.0f m (%.0f C)", tr("tropopause"), snd.tropoM, snd.tropoTempC); }
    if (snd.hasFreezing) { ImGui::SameLine(0, 16 * gUi); ImGui::Text("%s %.0f m", tr("freezing level"), snd.freezingM); }
    if (snd.burst) { ImGui::SameLine(0, 16 * gUi); ImGui::Text("%s %.0f m", tr("burst"), snd.burstM); }
    if (!snd.burst) {
        static float burstKm = (float)plat::prefs().getD("sondeBurstKm", 30.0);
        ImGui::SetNextItemWidth(120 * gUi);
        if (ImGui::SliderFloat(tr("assumed burst (km)"), &burstKm, 15, 40, "%.1f")) { plat::prefs().setD("sondeBurstKm", burstKm); plat::prefs().flush(); }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("The burst height is not measured before it happens: 30 km suits a 600-800 g balloon. The landing point below moves with it."));
        const dect2::SondeEarlyLanding e = dect2::predictSondeLandingAscent(s->track, s->lat, s->lon, s->altM, burstKm * 1000.0);
        if (e.ok) ImGui::TextColored(ImVec4(0.95f, 0.75f, 0.30f, 1), "%s %.4f %.4f: %s", tr("early landing estimate"), e.lat, e.lon, e.text.c_str());
    }
    if (!ImGui::BeginTable("##sndg", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit, ImVec2(0, ImGui::GetContentRegionAvail().y))) return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn(tr("Layer (m)")); ImGui::TableSetupColumn(tr("Wind")); ImGui::TableSetupColumn(tr("Temp C")); ImGui::TableSetupColumn(tr("Lapse K/km")); ImGui::TableSetupColumn(tr("Points"));
    ImGui::TableHeadersRow();
    for (size_t i = snd.layers.size(); i-- > 0;) {
        const auto& L = snd.layers[i];
        ImGui::TableNextRow();
        ImGui::TableNextColumn(); ImGui::Text("%.0f", L.baseM);
        ImGui::TableNextColumn(); if (L.hasWind) ImGui::Text("%03.0f / %.1f m/s", L.windFromDeg, L.windMs); else ImGui::TextDisabled("-");
        ImGui::TableNextColumn(); if (L.hasTemp) ImGui::Text("%.1f", L.tempC); else ImGui::TextDisabled("-");
        ImGui::TableNextColumn(); if (L.hasLapse) ImGui::Text("%.1f", L.lapseKkm); else ImGui::TextDisabled("-");
        ImGui::TableNextColumn(); ImGui::Text("%d", L.points);
    }
    ImGui::EndTable();
}


bool descending(const SondeInfo& s) { return s.hasVel && s.vSpeed < -1.0 && s.maxAltM > s.altM + 200; }

void tick(App& a) {
    sondeSitesTick(a, live(a));
    loadState();
    pushTypeFilter(a);
    if (a.engine.running()) {
        dect2::SondeReceiver& r = a.engine.sonde();
        if (S.pushedCenter != a.freqMhz) { r.setCenterMhz(a.freqMhz); S.pushedCenter = a.freqMhz; }
    } else {
        S.pushedCenter = 0;
    }
    if (live(a) && a.rx.seq != S.lastSeq) {
        S.lastSeq = a.rx.seq;
        const SondeInfo* s = selected(a.rx.sonde);
        if (s && s->hasPos && S.mapFollow) { S.map.lat = s->lat; S.map.lon = s->lon; }
    }
    if (!a.engine.running()) S.lastSeq = 0;
    sondeNmeaTick(live(a) && a.engine.running() ? selected(a.rx.sonde) : nullptr);   // NMEA output of the selected sonde (off until ticked)
    sondeLiveKmlTick(live(a) && a.engine.running() ? selected(a.rx.sonde) : nullptr);   // live Google Earth KML (off until "Live Google Earth..." is pressed)
    if (S.autoStart) {   // the optional start at a launch window: a receiver already running uses up the window, so a stop by hand stays a stop
        const dect2::ease::SondeWindow w = dect2::ease::sondeWindow((int64_t)time(nullptr));
        const bool busy = a.engine.running() || txActive();
        const bool due = dect2::ease::sondeAutoStartDue(w, S.autoFired, S.autoStart, busy);
        if (w.inWindow && w.id != S.autoFired && (busy || due)) { S.autoFired = w.id; plat::prefs().setD("sondeAutoFired", (double)w.id); }
        if (due) startReceiver(a);
    }
}

std::string heardText(double s) {
    char b[24];
    if (s < 90) snprintf(b, sizeof b, "%.0f s", s);
    else if (s < 5400) snprintf(b, sizeof b, "%.0f min", s / 60);
    else snprintf(b, sizeof b, "%.1f h", s / 3600);
    return b;
}

// ---------------------------------------------------------------- drawing pieces

void mapView(App& a, ImVec2 size) {
    const SondeTelemetry& t = a.rx.sonde;
    const bool on = live(a);
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const double lat0 = S.map.lat, lon0 = S.map.lon; const int zoom0 = S.map.zoom;
    mylocmap::forceMetric(true);   // the sonde screens use km everywhere, also in the pointer readout
    adsbmap::draw(S.map, size);
    mylocmap::forceMetric(false);
    if (S.map.lat != lat0 || S.map.lon != lon0 || S.map.zoom != zoom0) S.mapFollow = false;   // panned or zoomed (the wheel at the centre moves nothing)
    ImVec2 click;
    const bool clicked = adsbmap::clickedAt(click);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(p0, ImVec2(p0.x + size.x, p0.y + size.y), true);
    sondeSitesDraw(a, dl, p0, size, S.map.zoom);   // launch sites in view, their landings, my station or chase car (sonde_sites_ui.cpp)
    const SondeInfo* sel = on ? selected(t) : nullptr;
    predictionDraw(dl, sel, size.x, p0, size);
    const SondeInfo* hit = nullptr;
    float hitD = 18.f * gUi;
    if (on) for (const auto& s : t.sondes) {
        if (!s.hasPos) continue;
        const bool isSel = &s == sel;
        const ImU32 col = typeColour(s.kind, isSel ? 1.f : 0.75f);
        if (s.trackIncluded && s.track.size() > 1) {
            ImVec2 prev = adsbmap::project(s.track[0].lat, s.track[0].lon);
            for (size_t i = 1; i < s.track.size(); i++) {
                const ImVec2 q = adsbmap::project(s.track[i].lat, s.track[i].lon);
                dl->AddLine(prev, q, col, isSel ? 2.4f * gUi : 1.4f * gUi);
                prev = q;
            }
        }
        const ImVec2 q = adsbmap::project(s.lat, s.lon);
        // balloon: a round marker with a short string; a falling sonde (after the burst) is drawn as a diamond
        if (descending(s)) {
            const float r = 6 * gUi;
            dl->AddQuadFilled(ImVec2(q.x, q.y - r), ImVec2(q.x + r, q.y), ImVec2(q.x, q.y + r), ImVec2(q.x - r, q.y), col);
        } else {
            dl->AddCircleFilled(ImVec2(q.x, q.y - 4 * gUi), 5 * gUi, col, 20);
            dl->AddLine(ImVec2(q.x, q.y + gUi), ImVec2(q.x, q.y + 6 * gUi), col, 1.2f * gUi);
        }
        if (isSel) dl->AddCircle(q, 10 * gUi, IM_COL32(255, 255, 255, 230), 28, 1.6f);
        if (s.hasVel && s.vSpeed < -1.0) {   // predicted landing: a dashed line and a cross
            const dect2::SondeLanding ld = landing(s);
            const dect2::SondePrediction* p40 = (ld.valid && isSel && sondePredict40On()) ? sondePredict40(s, true, nullptr) : nullptr;
            if (p40) sondePredict40Draw(dl, *p40);   // the selected sonde: path, ensemble, 50 / 95 % circles, ellipse, time to landing
            if (ld.valid) {
                const ImVec2 e = adsbmap::project(ld.lat, ld.lon);
                const float dx = e.x - q.x, dy = e.y - q.y, len = std::hypot(dx, dy);
                for (float u = 0; u + 5 * gUi < len; u += 10 * gUi) dl->AddLine(ImVec2(q.x + dx * u / len, q.y + dy * u / len), ImVec2(q.x + dx * (u + 5 * gUi) / len, q.y + dy * (u + 5 * gUi) / len), col, 1.2f * gUi);
                const float r = 6 * gUi;
                dl->AddLine(ImVec2(e.x - r, e.y - r), ImVec2(e.x + r, e.y + r), IM_COL32(255, 80, 70, 255), 2.f * gUi);
                dl->AddLine(ImVec2(e.x - r, e.y + r), ImVec2(e.x + r, e.y - r), IM_COL32(255, 80, 70, 255), 2.f * gUi);
            }
        }
        char b[48]; snprintf(b, sizeof b, "%s  %.1f km", s.serial.c_str(), s.altM / 1000.0);
        adsbmap::mapLabel(dl, ImVec2(q.x + 9 * gUi, q.y - 8 * gUi), IM_COL32(235, 238, 240, s.active ? 255 : 150), b);
        const float d = std::hypot(q.x - click.x, q.y - click.y);
        if (clicked && d < hitD) { hitD = d; hit = &s; }
    }
    dl->PopClipRect();
    if (hit) { S.sel = hit->serial; S.mapFollow = true; }
    ImGui::SetCursorScreenPos(ImVec2(p0.x + 8 * gUi, p0.y + 8 * gUi));
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.06f, 0.07f, 0.08f, 0.85f));
    if (ImGui::Button("+", ImVec2(26 * gUi, 0))) S.map.zoom = std::min(adsbmap::kMaxZoom, S.map.zoom + 1); if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Zoom in"));
    ImGui::SameLine(0, 2 * gUi);
    if (ImGui::Button("-", ImVec2(26 * gUi, 0))) S.map.zoom = std::max(adsbmap::kMinZoom, S.map.zoom - 1); if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Zoom out"));
    ImGui::SameLine(0, 6 * gUi);
    if (ImGui::Button("follow")) { S.mapFollow = true; if (sel && sel->hasPos) { S.map.lat = sel->lat; S.map.lon = sel->lon; } }
    ImGui::SameLine(0, 6 * gUi);
    if (ImGui::Button(tr("me / prediction##sondeme"))) ImGui::OpenPopup("##sondemepop");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("My station or chase car on the map (GPS), and the online flight prediction"));
    ImGui::PopStyleColor();
    if (ImGui::BeginPopup("##sondemepop")) {
        sondeChaseControls(a);
        ImGui::Separator();
        if (ImGui::Checkbox(tr("Online flight prediction of the selected sonde (Tawhiri, SondeHub predictor)##sondepred"), &S.predOnline)) plat::prefs().setB("sondePredOnline", S.predOnline);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Sends the sonde's position, altitude, climb or fall rate and time to api.v2.sondehub.org/tawhiri, at most once a minute, and draws the predicted path dotted with the burst and landing. Off: nothing is asked."));
        if (ImGui::Button(tr("Predict online now (one request)##sondepnow"))) { S.predOnceSerial = S.selShown; S.predAskNow = true; }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Asks the public SondeHub predictor (Tawhiri) once for the selected sonde and draws its landing point and path dotted, next to OnAir SDR's own prediction. Nothing is asked until you press it, and nothing repeats unless the tick box above is on. Needs a network connection; if it fails, the reason is shown on the map."));
        ImGui::SetNextItemWidth(120 * gUi);
        if (ImGui::SliderFloat(tr("burst altitude (km)##sondepb"), &S.predBurstKm, 15, 40, "%.1f")) plat::prefs().setD("sondePredBurstKm", S.predBurstKm);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Height the online predictor assumes the balloon bursts at, while the sonde still climbs. Kilometres. Typical 25 to 35 (a 350 g balloon: about 30)."));
        ImGui::SetNextItemWidth(120 * gUi);
        if (ImGui::SliderFloat(tr("descent at sea level (m/s)##sondepd"), &S.predDescent, 2, 12, "%.1f")) plat::prefs().setD("sondePredDescent", S.predDescent);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("How fast the parachute falls near the ground, assumed by the online predictor before the burst. Metres per second. Typical 5 (RS41 about 5, DFM about 6)."));
        ImGui::TextDisabled("%s", tr("Used while the sonde climbs; once it falls, the measured fall rate is used."));
        if (!predictor().lastUrl().empty()) { ImGui::PushTextWrapPos(420 * gUi); ImGui::TextDisabled("%s %s", tr("last request:"), predictor().lastUrl().c_str()); ImGui::PopTextWrapPos(); }
        ImGui::Separator();
        sondePredict40Network();
        ImGui::EndPopup();
    }
    ImGui::SameLine(0, 6 * gUi);
    adsbmap::tileControls("never the position itself");
    plat::prefs().setI("sondeZoom", S.map.zoom);
    if (!on || !sel || !sel->hasPos) {
        ImGui::SetCursorScreenPos(ImVec2(p0.x + 8 * gUi, p0.y + size.y - ImGui::GetTextLineHeight() - 6 * gUi));
        adsbmap::legend(size.x, "%s", !on ? "start the receiver" : t.sondes.empty() ? "no sonde heard yet" : "no position yet");
    }
    ImGui::SetCursorScreenPos(ImVec2(p0.x, p0.y + size.y));
    ImGui::Dummy(ImVec2(0, 0));   // an item after SetCursorScreenPos: ImGui otherwise reports "extend window/parent boundaries"
}

// the sondes heard, most recently heard first (the receiver sorts them); a click selects
void sondeTable(App& a, bool compact) {
    const SondeTelemetry& t = a.rx.sonde;
    const bool on = live(a);
    const int cols = compact ? 5 : 11;
    {
        static std::string note;
        resexp::Table x; x.cols = {"serial", "type", "frequency_mhz", "lat", "lon", "alt_m", "vspeed_ms", "hspeed_ms", "heading_deg", "temp_c", "humidity", "pressure_hpa", "sats", "snr_db", "frames_ok", "frames_bad"};
        if (on) for (const auto& s : t.sondes)
            x.add({s.serial, s.type, s.freqHz > 0 ? resexp::num(s.freqHz / 1e6, 4) : "", s.hasPos ? resexp::num(s.lat, 6) : "", s.hasPos ? resexp::num(s.lon, 6) : "",
                   s.hasPos ? resexp::num(s.altM, 0) : "", s.hasVel ? resexp::num(s.vSpeed, 1) : "", s.hasVel ? resexp::num(s.hSpeed, 1) : "", s.hasVel ? resexp::num(s.headingDeg, 0) : "",
                   s.hasTemp ? resexp::num(s.tempC, 1) : "", s.hasHumidity ? resexp::num(s.humidity, 0) : "", s.hasPressure ? resexp::num(s.pressureHpa, 1) : "",
                   s.sats >= 0 ? std::to_string(s.sats) : "", resexp::num(s.snrDb, 0), std::to_string(s.framesOk), std::to_string(s.framesBad)});
        kit::exportBar(x, "sonde", note, compact ? "sdxs" : "sdxf");
    }
    if (!ImGui::BeginTable(compact ? "##sd_s" : "##sd_f", cols, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_ScrollX | ImGuiTableFlags_SizingFixedFit, ImVec2(0, ImGui::GetContentRegionAvail().y))) return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("Type"); ImGui::TableSetupColumn("Serial"); ImGui::TableSetupColumn("Alt m");
    if (!compact) { ImGui::TableSetupColumn("MHz"); ImGui::TableSetupColumn("V m/s"); }
    ImGui::TableSetupColumn("Temp");
    if (!compact) { ImGui::TableSetupColumn("Sats"); ImGui::TableSetupColumn("SNR dB"); ImGui::TableSetupColumn("Frames"); }
    ImGui::TableSetupColumn("Heard");
    ImGui::TableHeadersRow();
    if (on) {
        const SondeInfo* sel = selected(t);
        for (const auto& s : t.sondes) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(typeColour(s.kind)));
            if (ImGui::Selectable((s.type + "##" + s.serial).c_str(), &s == sel, ImGuiSelectableFlags_SpanAllColumns)) { S.sel = s.serial; S.mapFollow = true; }
            ImGui::PopStyleColor();
            ImGui::TableNextColumn(); ImGui::TextUnformatted(s.serial.c_str());
            ImGui::TableNextColumn(); if (s.hasPos) ImGui::Text("%.0f", s.altM); else ImGui::TextUnformatted("-");
            if (!compact) {
                ImGui::TableNextColumn(); if (s.freqHz > 0) ImGui::Text("%.3f", s.freqHz / 1e6); else ImGui::TextUnformatted("-");
                ImGui::TableNextColumn(); if (s.hasVel) ImGui::Text("%+.1f", s.vSpeed); else ImGui::TextUnformatted("-");
            }
            ImGui::TableNextColumn(); if (s.hasTemp) ImGui::Text("%.1f", s.tempC); else ImGui::TextUnformatted("-");
            if (!compact) {
                ImGui::TableNextColumn(); if (s.sats >= 0) ImGui::Text("%d", s.sats); else ImGui::TextUnformatted("-");
                ImGui::TableNextColumn(); ImGui::Text("%.0f", s.snrDb);
                ImGui::TableNextColumn(); ImGui::Text("%llu/%llu", (unsigned long long)s.framesOk, (unsigned long long)(s.framesOk + s.framesBad));
            }
            ImGui::TableNextColumn();
            if (!s.active) ImGui::PushStyleColor(ImGuiCol_Text, pal::grey());
            ImGui::TextUnformatted(heardText(s.lastHeardS).c_str());
            if (!s.active) ImGui::PopStyleColor();
        }
    }
    ImGui::EndTable();
}

// when balloons usually go up: the rule of thumb and the optional start
void launchInfo() {
    const dect2::ease::SondeWindow w = dect2::ease::sondeWindow((int64_t)time(nullptr));
    ImGui::PushTextWrapPos(0);
    if (w.inWindow && w.secsToLaunch > 0) ImGui::TextDisabled(tr("Most sites launch near 11:15 and 23:15 UTC. The next launch is in about %d min."), w.secsToLaunch / 60 + 1);
    else if (w.inWindow) ImGui::TextDisabled("%s", tr("Most sites launch near 11:15 and 23:15 UTC. A launch window is open now, a flight lasts about two hours."));
    else ImGui::TextDisabled(tr("Most sites launch near 11:15 and 23:15 UTC. Next window in %d h %d min."), w.secsToLaunch / 3600, (w.secsToLaunch % 3600) / 60);
    ImGui::PopTextWrapPos();
    if (ImGui::Checkbox(tr("Start by itself at the next launch window"), &S.autoStart)) {
        plat::prefs().setB("sondeAutoStart", S.autoStart);
        if (S.autoStart && w.inWindow) { S.autoFired = w.id; plat::prefs().setD("sondeAutoFired", (double)w.id); }   // ticked inside a window: the next one
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("While this mode is on screen and the receiver is stopped. It starts once per window; if you stop it, it stays stopped until the next one. Site times vary."));
}

// every field of one sonde
void detailCard(const App& a) {
    const SondeTelemetry& t = a.rx.sonde;
    const bool on = live(a);
    const SondeInfo* sp = on ? selected(t) : nullptr;
    auto kv = [&](const char* k, const std::string& v) { ImGui::TextDisabled("%s", k); kvColumn(92 * gUi); ImGui::PushFont(a.mono, 0); ImGui::PushTextWrapPos(0); ImGui::TextUnformatted(v.c_str()); ImGui::PopTextWrapPos(); ImGui::PopFont(); };
    ImGui::PushStyleColor(ImGuiCol_Text, pal::heading());
    if (sp) ImGui::Text("%s  %s", sp->subtype.empty() ? sp->type.c_str() : sp->subtype.c_str(), sp->serial.c_str());
    else { ImGui::PushTextWrapPos(0); ImGui::TextUnformatted(on ? (t.state == 0 ? "searching" : "no sonde decoded yet") : "stopped"); ImGui::PopTextWrapPos(); }
    ImGui::PopStyleColor();
    if (!sp) launchInfo();
    const SondeInfo e;
    const SondeInfo& s = sp ? *sp : e;
    char b[96];
    auto txt = [&](bool ok, const char* fmt, double v) -> std::string { if (!sp || !ok) return "-"; snprintf(b, sizeof b, fmt, v); return b; };
    if (sp && s.freqHz > 0) snprintf(b, sizeof b, "%.3f MHz (%+.1f kHz)", s.freqHz / 1e6, s.offsetHz / 1e3); else if (sp) snprintf(b, sizeof b, "%+.1f kHz from centre", s.offsetHz / 1e3); else snprintf(b, sizeof b, "-");
    kv("frequency", b);
    if (sp && s.hasPos) snprintf(b, sizeof b, "%.5f", s.lat); else snprintf(b, sizeof b, "-");
    kv("latitude", b);
    if (sp && s.hasPos) snprintf(b, sizeof b, "%.5f", s.lon); else snprintf(b, sizeof b, "-");
    kv("longitude", b);
    kv("altitude", txt(s.hasPos, "%.0f m", s.altM));
    kv("max altitude", txt(s.hasPos, "%.0f m", s.maxAltM));
    if (sp && s.hasVel) snprintf(b, sizeof b, "%+.1f m/s", s.vSpeed); else snprintf(b, sizeof b, "-");
    kv("vertical", b);
    if (sp && s.hasVel) snprintf(b, sizeof b, "%.1f m/s, %.0f deg", s.hSpeed, s.headingDeg); else snprintf(b, sizeof b, "-");
    kv("horizontal", b);
    kv("satellites", sp && s.sats >= 0 ? std::to_string(s.sats) : "-");
    kv("temperature", txt(s.hasTemp, "%.1f C", s.tempC));
    kv("humidity", txt(s.hasHumidity, "%.0f %%", s.humidity));
    kv("pressure", txt(s.hasPressure, "%.1f hPa", s.pressureHpa));
    kv("battery", txt(sp && s.batteryV >= 0, "%.1f V", s.batteryV));
    if (sp && s.burstKillS >= 0) snprintf(b, sizeof b, "%d min", s.burstKillS / 60); else snprintf(b, sizeof b, "-");
    kv("kill timer", b);
    if (sp && s.hasPos && s.hasVel && s.vSpeed < -1.0) {   // a falling sonde: where it should land and how far that is from you
        const dect2::SondeLanding ld = landing(s);
        if (ld.valid) {
            snprintf(b, sizeof b, "%.4f, %.4f in %d:%02d", ld.lat, ld.lon, (int)ld.secondsLeft / 60, (int)ld.secondsLeft % 60);
            kv("landing (estimate)", b);
            if (sondePredict40On()) if (const dect2::SondePrediction* p = sondePredict40(s, s.serial == S.selShown, nullptr)) {
                if (p->hasSpread) { snprintf(b, sizeof b, "50 %% within %.0f m, 95 %% within %.0f m", p->r50M, p->r95M); kv("landing spread", b); }
                snprintf(b, sizeof b, "%.0f m%s", p->groundM, p->groundFromTerrain ? " (terrain)" : " (no terrain: fixed)");
                kv("ground there", b);
                ImGui::PushTextWrapPos(0); ImGui::TextDisabled("%s", p->text.c_str()); ImGui::PopTextWrapPos();
            }
            if (receiverLocationSet()) {
                double mla, mlo, km, br;
                receiverLocation(mla, mlo);
                dect2::greatCircle(mla, mlo, ld.lat, ld.lon, km, br);
                snprintf(b, sizeof b, "%.1f km at %.0f deg from you", km, br);
                kv("landing from you", b);
            }
            if (ImGui::SmallButton("copy landing position")) { snprintf(b, sizeof b, "%.5f, %.5f", ld.lat, ld.lon); ImGui::SetClipboardText(b); }
        }
    }
    if (sp && (s.trackIncluded || s.hasPos)) {   // the flight as a track: ascent and descent lines, launch, burst, landing (dect2/sonde/sonde_flight.h)
        static std::string tnote;
        const dect2::SondeFlight fl = dect2::sondeFlight(s, s.hasVel && s.vSpeed < -1.0 ? landing(s) : dect2::SondeLanding());
        auto put = [&](const char* ext, const std::string& body) {
            const std::string p = saveFileDialog((s.serial + ext).c_str());
            if (p.empty()) return;
            std::ofstream o(std::filesystem::path(reinterpret_cast<const char8_t*>(p.c_str())), std::ios::binary);
            o << body;
            tnote = o ? std::string("saved ") + p : std::string("could not write ") + p;
            if (!o) DIAG(481207, "The radiosonde file could not be written (%s).", p.c_str());
        };
        if (ImGui::SmallButton("Save CSV...")) put(".csv", dect2::xport::toCsv(dect2::xport::sondeTrackTable(s)));
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("The track points of this flight as a table: time, latitude, longitude and altitude"));
        ImGui::SameLine();
        if (ImGui::SmallButton("track KML...")) put(".kml", dect2::xport::toKml(fl.points, fl.tracks, s.serial));
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The flight for Google Earth or OsmAnd: the ascent and the descent as lines with altitude, the launch, the burst and the landing (or the predicted landing).");
        ImGui::SameLine();
        if (ImGui::SmallButton("GPX...")) put(".gpx", dect2::xport::toGpx(fl.points, fl.tracks, s.serial));
        sondeLiveKmlControls(&s);
        if (!tnote.empty()) { ImGui::SameLine(); ImGui::TextDisabled("%s", tnote.c_str()); }
    }
    if (sp && s.hasTime) { time_t tt = (time_t)s.unixTime; struct tm g;
#ifdef _WIN32
        gmtime_s(&g, &tt);
#else
        gmtime_r(&tt, &g);
#endif
        snprintf(b, sizeof b, "%04d-%02d-%02d %02d:%02d:%02d", g.tm_year + 1900, g.tm_mon + 1, g.tm_mday, g.tm_hour, g.tm_min, g.tm_sec); } else snprintf(b, sizeof b, "-");
    kv("UTC", b);
    if (sp) snprintf(b, sizeof b, "%d  (%llu ok, %llu bad)", s.frame, (unsigned long long)s.framesOk, (unsigned long long)s.framesBad); else snprintf(b, sizeof b, "-");
    kv("frame", b);
    kv("signal", sp ? txt(true, "%.0f dB in 10 kHz", s.snrDb) : "-");
    if (sp && s.calTotal > 0) {
        ImGui::TextDisabled("calibration");
        ImGui::SameLine(92 * gUi);
        char cb[24]; snprintf(cb, sizeof cb, "%d/%d", s.calDone, s.calTotal);
        ImGui::ProgressBar((float)s.calDone / (float)s.calTotal, ImVec2(-1, 0), cb);
    }
    if (sp && !s.note.empty()) ImGui::TextDisabled("%s", s.note.c_str());
    if (sp && s.hasPos) {
        if (ImGui::SmallButton("copy position")) { snprintf(b, sizeof b, "%.6f, %.6f", s.lat, s.lon); ImGui::SetClipboardText(b); }
    }
}

// the band as a strip with the carriers the search found: assigned ones filled, the others hollow
void carrierStrip(const App& a, ImVec2 size) {
    const SondeTelemetry& t = a.rx.sonde;
    const bool on = live(a);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##sdcar", size);
    dl->AddRectFilled(p0, ImVec2(p0.x + size.x, p0.y + size.y), IM_COL32(8, 9, 10, 255));
    if (!on || t.bandHz <= 0) return;
    const float base = p0.y + size.y - 14 * gUi, top = p0.y + 4 * gUi;
    dl->AddLine(ImVec2(p0.x, base), ImVec2(p0.x + size.x, base), IM_COL32(60, 63, 66, 255));
    for (int i = 0; i <= 4; i++) {
        const float x = p0.x + size.x * (float)i / 4.f;
        dl->AddLine(ImVec2(x, base), ImVec2(x, base + 3 * gUi), IM_COL32(90, 93, 96, 255));
        if (t.centerHz > 0) {
            char b[24]; snprintf(b, sizeof b, "%.1f", (t.centerHz + t.bandHz * ((double)i / 4.0 - 0.5)) / 1e6);
            const ImVec2 ts = ImGui::CalcTextSize(b);
            dl->AddText(ImVec2(std::clamp(x - ts.x * 0.5f, p0.x, p0.x + size.x - ts.x), base + 2 * gUi), IM_COL32(140, 144, 148, 255), b);
        }
    }
    for (const auto& c : t.carriers) {
        const float x = p0.x + size.x * (float)(0.5 + c.offsetHz / t.bandHz);
        if (x < p0.x || x > p0.x + size.x) continue;
        const float h = std::clamp(c.levelDb / 40.f, 0.1f, 1.f) * (base - top);
        const ImU32 col = c.assigned ? IM_COL32(110, 200, 130, 255) : IM_COL32(150, 154, 158, 255);
        if (c.assigned) dl->AddRectFilled(ImVec2(x - 2 * gUi, base - h), ImVec2(x + 2 * gUi, base), col);
        else dl->AddRect(ImVec2(x - 2 * gUi, base - h), ImVec2(x + 2 * gUi, base), col);
    }
}

// ---------------------------------------------------------------- the hooks

void tab(App& a) {
    kit::modeHeader({13, "Radiosondes", live(a) ? 1 : a.engine.running() ? 2 : 0, -1000.f, a.freqMhz * 1e6});
    kit::modeNav("sondev", S.viewMode, {{tr("Live"), 0}, {tr("Tracks"), 2}, {tr("Table"), 1, true}, {tr("Sounding"), 3, true}, {tr("Sites"), 4, true}});
    if (S.viewMode == 2) { kit::sessionItems(13, 3, "sonde"); return; }
    if (S.viewMode == 3) { soundingView(a); return; }
    const float W = ImGui::GetContentRegionAvail().x, H = ImGui::GetContentRegionAvail().y;
    if (S.viewMode == 1) { sondeTable(a, false); return; }
    if (S.viewMode == 4) { sondeSitesView(a); return; }
    const float cw = std::min(300.f * gUi, W * 0.32f);
    ImGui::BeginChild("##sonde_l", ImVec2(W - cw - 8 * gUi, H));
    mapView(a, ImGui::GetContentRegionAvail());
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("##sonde_r", ImVec2(0, H));
    detailCard(a);
    ImGui::EndChild();
}

void list(App& a) {
    if (!live(a)) { { ImGui::PushTextWrapPos(0); ImGui::TextDisabled(a.engine.running() ? "starting" : "start the receiver to see sondes"); ImGui::PopTextWrapPos(); } return; }
    const SondeTelemetry& t = a.rx.sonde;
    int act = 0;
    for (const auto& s : t.sondes) act += s.active ? 1 : 0;
    { ImGui::PushTextWrapPos(0); ImGui::TextDisabled("%zu heard, %d active", t.sondes.size(), act); ImGui::PopTextWrapPos(); }
    sondeTable(a, true);
}

void receiver(App& a) {
    const SondeTelemetry& t = a.rx.sonde;
    if (!live(a)) { ImGui::TextDisabled("%s", a.engine.running() ? "starting" : "stopped"); return; }
    auto kv = [&](const char* k, const char* fmt, auto... v) { ImGui::TextDisabled("%s", k); kvColumn(130 * gUi); ImGui::PushFont(a.mono, 0); ImGui::PushTextWrapPos(0); ImGui::Text(fmt, v...); ImGui::PopTextWrapPos(); ImGui::PopFont(); };
    kv("band", "%.3f MHz wide, centre %.3f MHz", t.bandHz / 1e6, t.centerHz / 1e6);
    kv("channels", "%d of %d in use", t.channelsUsed, t.channelsMax);
    kv("carrier searches", "%llu, %zu carriers now", (unsigned long long)t.searches, t.carriers.size());
    kv("frames", "%llu good, %llu failed the check", (unsigned long long)t.blocksOk, (unsigned long long)t.blocksBad);
    kv("signal time", "%.1f s", t.streamTimeS);
    ImGui::Spacing();
    { ImGui::PushTextWrapPos(0); ImGui::TextDisabled("Carriers found in the band"); ImGui::PopTextWrapPos(); }
    if (ImGui::BeginTable("##sdcar_t", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_ScrollX | ImGuiTableFlags_SizingFixedFit, ImVec2(0, ImGui::GetContentRegionAvail().y))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Frequency"); ImGui::TableSetupColumn("Level dB"); ImGui::TableSetupColumn("Channel"); ImGui::TableSetupColumn("Sonde");
        ImGui::TableHeadersRow();
        for (const auto& c : t.carriers) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            if (c.freqHz > 0) ImGui::Text("%.4f MHz", c.freqHz / 1e6); else ImGui::Text("%+.1f kHz", c.offsetHz / 1e3);
            ImGui::TableNextColumn(); ImGui::Text("%.0f", c.levelDb);
            ImGui::TableNextColumn(); if (c.assigned) ImGui::Text("%d", c.channel); else ImGui::TextUnformatted("-");
            ImGui::TableNextColumn();
            const SondeInfo* who = nullptr;
            for (const auto& s : t.sondes) if (c.assigned && s.channel == c.channel) who = &s;
            ImGui::TextUnformatted(who ? (who->type + " " + who->serial).c_str() : c.assigned ? "listening" : "");
        }
        ImGui::EndTable();
    }
}

// the bottom row: altitude against time and temperature against altitude of the selected sonde, and the carriers in the band
void panels(App& a) {
    const SondeTelemetry& t = a.rx.sonde;
    const bool on = live(a);
    const SondeInfo* s = on ? selected(t) : nullptr;
    const float W = ImGui::GetContentRegionAvail().x, H = ImGui::GetContentRegionAvail().y;
    const float gap = 12 * gUi, plotH = std::max(60.f, H - ImGui::GetTextLineHeightWithSpacing() - 6);
    const float w = std::max(120.f, (W - 4 * gap) / 3.f);
    const bool haveTrack = s && s->trackIncluded && s->track.size() > 1;
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + gap * 0.5f);
    ImGui::BeginGroup();
    captionFit(w, "Altitude against time");
    if (plt::BeginPlot("##sd_alt", ImVec2(w, plotH), plt::Flags_NoLegend | plt::Flags_NoTitle)) {
        plt::SetupAxes("minutes", "km", plt::AxisFlags_AutoFit, plt::AxisFlags_AutoFit);
        if (haveTrack) {
            std::vector<float> x, y;
            const double t0 = s->track.front().unixT;
            for (const auto& p : s->track) { x.push_back((float)((p.unixT - t0) / 60.0)); y.push_back(p.altM / 1000.f); }
            if (s->track.back().unixT == s->track.front().unixT) for (size_t i = 0; i < x.size(); i++) x[i] = (float)i;   // a sonde without time: the point number
            plt::PlotLine("alt", x.data(), y.data(), (int)x.size());
        }
        plt::EndPlot();
    }
    ImGui::EndGroup();
    ImGui::SameLine(0, gap);
    ImGui::BeginGroup();
    captionFit(w, "Temperature against altitude");
    if (plt::BeginPlot("##sd_temp", ImVec2(w, plotH), plt::Flags_NoLegend | plt::Flags_NoTitle)) {
        plt::SetupAxes("deg C", "km", plt::AxisFlags_AutoFit, plt::AxisFlags_AutoFit);
        if (haveTrack) {
            std::vector<float> x, y;
            for (const auto& p : s->track) if (p.tempC > -900.f) { x.push_back(p.tempC); y.push_back(p.altM / 1000.f); }
            if (x.size() > 1) plt::PlotLine("T", x.data(), y.data(), (int)x.size());
        }
        plt::EndPlot();
    }
    ImGui::EndGroup();
    ImGui::SameLine(0, gap);
    ImGui::BeginGroup();
    captionFit(w, "Carriers in the band (filled: being received)");
    carrierStrip(a, ImVec2(w, plotH));
    ImGui::EndGroup();
}

void status(App& a) {
    const bool run = a.engine.running(), on = live(a);
    const SondeTelemetry& t = a.rx.sonde;
    const SignalStats& st = a.spec.stats;
    const AdcStatus adc = classifyAdc(st.rmsDbfs, st.peak, st.clipFraction);
    StatusPanel panel;   // a tinted panel behind the status lines (they wrap in a narrow window)
    int act = 0;
    bool pos = false;
    if (on) for (const auto& s : t.sondes) { act += s.active ? 1 : 0; pos = pos || (s.active && s.hasPos); }
    lamp("IQ", run ? (adc == AdcStatus::Overload ? 3 : (adc == AdcStatus::Good ? 1 : 2)) : 0, (int)Ic::Wave); flowNext(12 * gUi);
    lamp("Carrier", !on ? 0 : !t.carriers.empty() ? 1 : 0); flowNext(12 * gUi);
    lamp("Decoding", !on ? 0 : act > 0 ? 1 : t.state > 0 ? 2 : 0); flowNext(12 * gUi);
    lamp("Position", !on ? 0 : pos ? 1 : 0); flowNext(10 * gUi);
    ImGui::TextDisabled("|"); flowNext(10 * gUi);
    auto ro = [&](const char* label, const std::string& val) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", label); ImGui::SameLine(0, 5 * gUi);
        ImGui::PushFont(a.mono, 0); ImGui::TextUnformatted(val.c_str()); ImGui::PopFont();
        flowNext(15 * gUi);
    };
    char b[64];
    if (!on) { ro("State", run ? "starting" : "stopped"); return; }
    ro("State", act > 0 ? "Decoding" : t.state > 0 ? "Signal" : "Searching");
    snprintf(b, sizeof b, "%d active of %zu", act, t.sondes.size()); ro("Sondes", b);
    snprintf(b, sizeof b, "%zu", t.carriers.size()); ro("Carriers", b);
    snprintf(b, sizeof b, "%llu / %llu", (unsigned long long)t.blocksOk, (unsigned long long)(t.blocksOk + t.blocksBad)); ro("Frames", b);
}

void summary(const App& a, std::string& l1, std::string& l2) {
    l1 = "Radiosonde";
    if (live(a)) l2 = dect2::sondeSummary(a.rx.sonde);
}

void tuner(App& a, bool& retune) {
    loadState();
    ImGui::TextDisabled("Band");
    ImGui::SetNextItemWidth(std::min(230 * gUi, ImGui::GetContentRegionAvail().x));   // no wider than the side panel
    const bool std403 = std::fabs(a.freqMhz - 403.0) < 0.001;
    const bool std1680 = std::fabs(a.freqMhz - 1680.0) < 0.001;
    const char* bandLabel = std403 ? "400 to 406 MHz  (403.0)" : std1680 ? "1680 MHz (LMS6)" : "custom frequency";
    if (ImGui::BeginCombo("##sdband", bandLabel)) {
        if (ImGui::Selectable("400 to 406 MHz  (403.0)", std403)) { a.freqMhz = 403.0; retune = true; }
        if (ImGui::Selectable("1680 MHz (LMS6)", std1680)) { a.freqMhz = 1680.0; retune = true; }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Every sonde inside the captured width is found and decoded at the same time (up to 8).\nAt 8 Msps the whole 400 to 406 MHz band is not covered: centre it on the sondes you expect, or lower the rate\nand pick a centre near a launch site's frequency.\nLMS6 at 1680 MHz needs about 1 Msps or more and a wide analogue filter (~400 kHz); centre on 1680.0 MHz.");
}

void decoder(App& a, bool&) {
    loadState();
    ImGui::TextDisabled("CHANNELS"); ImGui::SameLine(0, 5 * gUi);
    static int maxCh = 8;
    ImGui::SetNextItemWidth(std::min(80 * gUi, ImGui::GetContentRegionAvail().x));   // no wider than the side panel
    if (ImGui::SliderInt("##sdch", &maxCh, 1, 8) && a.engine.running()) a.engine.sonde().setMaxChannels(maxCh);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("How many sondes are followed at once. Each one costs a little CPU.");
    sameLineIf(ImGui::CalcTextSize("clear list").x + 2 * ImGui::GetStyle().FramePadding.x, 8 * gUi);
    if (ImGui::SmallButton("clear list")) { a.engine.sonde().clearSondes(); S.sel.clear(); }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Forget the sondes heard so far (the receiver keeps following the carriers).");
    ImGui::TextDisabled("TYPE"); ImGui::SameLine(0, 5 * gUi);
    ImGui::SetNextItemWidth(std::min(170 * gUi, ImGui::GetContentRegionAvail().x));
    if (ImGui::Combo("##sdtype", &typeFilter(), kTypeNames, IM_ARRAYSIZE(kTypeNames))) { plat::prefs().setI("sondeTypeFilter", typeFilter()); pushTypeFilter(a); }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("List the sondes of one type only. Every sonde is still decoded, and uploads still see all of them.");
    if (ImGui::TreeNodeEx("Advanced##sdadv", ImGuiTreeNodeFlags_NoTreePushOnOpen)) {
        float w = avgWindowS();
        ImGui::TextDisabled("landing average"); ImGui::SameLine(); ImGui::SetNextItemWidth(std::min(100 * gUi, ImGui::GetContentRegionAvail().x));
        if (ImGui::SliderFloat("##sdavg", &w, 0.f, 60.f, "%.0f s")) plat::prefs().setD("sondeAvgS", w);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("A sonde under its parachute swings and spirals, which makes the landing prediction jump.\nThe drift and the climb / fall rate are averaged over this many seconds (default 10), also for the 4.0 prediction and for the online prediction request, and the wind of the layers still below is taken from the way up.\n0 uses the instantaneous velocity (the last few fixes in 4.0).");
        sondePredict40Advanced();
    }
}

void synth(App& a, bool& changed) {
    SynthConfig& sc = a.tune.synth;
    ImGui::TextDisabled("simulated sondes");
    // type mask: 0 means RS41, DFM and M10
    static const char* names[11] = {"RS41", "DFM", "M10", "M20", "RS92", "LMS6", "iMet", "iMet-54", "MRZ", "iMS-100", "GTH"};
    int mask = (int)sc.modeOpt[0];
    if (mask == 0) mask = 7;
    for (int i = 0; i < 11; i++) {
        flowNext();
        const int bit = 1 << i;
        bool on = (mask & bit) != 0;
        char id[16]; snprintf(id, sizeof id, "%s##sdm%d", names[i], i);
        if (ImGui::Checkbox(id, &on)) {
            const int nm = on ? (mask | bit) : (mask & ~bit);
            if (nm != 0) { sc.modeOpt[0] = nm == 7 ? 0 : nm; changed = true; }
        }
    }
    flowNext(); ImGui::SetNextItemWidth(90 * gUi);
    int n = sc.modeOpt[1] > 0 ? (int)sc.modeOpt[1] : 3;
    if (ImGui::SliderInt("##sdn", &n, 1, 7, "%d sondes")) { sc.modeOpt[1] = n == 3 && sc.modeOpt[0] == 0 ? 0 : n; changed = true; }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Taken in order RS41, DFM, M10 among the chosen types, then more of them at other frequencies. Three is the default flight from Dubai.");
    flowNext(); ImGui::TextDisabled("drift east"); ImGui::SameLine(); ImGui::SetNextItemWidth(100 * gUi);
    float east = sc.modeVal[0] != 0 ? (float)sc.modeVal[0] : 10.f;
    if (ImGui::SliderFloat("##sdeast", &east, 0.1f, 40.f, "%.0f m/s")) { sc.modeVal[0] = east; changed = true; }
    flowNext(); ImGui::TextDisabled("SNR"); ImGui::SameLine(); ImGui::SetNextItemWidth(100 * gUi);
    float snr = (float)sc.snrDb;
    if (ImGui::SliderFloat("##sdsnr", &snr, 8.f, 40.f, "%.0f dB")) { sc.snrDb = snr; changed = true; }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Signal to noise ratio of each sonde in 10 kHz. Below about 9 dB frames start to fail.");
    flowNext(); ImGui::TextDisabled("CFO"); ImGui::SameLine(); ImGui::SetNextItemWidth(100 * gUi);
    float cfo = (float)(sc.cfoHz / 1e3);
    if (ImGui::SliderFloat("##sdcfo", &cfo, -10, 10, "%.1f kHz")) { sc.cfoHz = cfo * 1e3; changed = true; }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("The radio's frequency error at 403 MHz (a sonde's own oscillator adds a few kHz).");
}

void meters(const App& a, std::vector<ModeMeter>& out) {
    const SondeTelemetry& t = a.rx.sonde;
    int act = 0;
    for (const auto& s : t.sondes) act += s.active ? 1 : 0;
    out.push_back({"SONDES", "%.0f", (double)act, 0, 8, act > 0 ? 1 : 0});
    out.push_back({"CARRIERS", "%.0f", (double)t.carriers.size(), 0, 16, t.carriers.empty() ? 0 : 1});
    out.push_back({"BEST SNR  dB", "%.0f", (double)t.snrDb, 0, 40, t.snrDb >= 15 ? 1 : t.snrDb >= 9 ? 2 : 3});
    const uint64_t tot = t.blocksOk + t.blocksBad;
    const double ok = tot > 0 ? 100.0 * (double)t.blocksOk / (double)tot : 0.0;
    out.push_back({"FRAMES OK  %", "%.0f", ok, 0, 100, tot == 0 ? 0 : ok >= 90 ? 1 : ok >= 60 ? 2 : 3});
}

} // namespace

// The predicted course of a sonde (4.0 prediction when on, else the simple landing): its position now, the ground track and the landing.
bool sondePredictedCourse(const dect2::SondeInfo& s, std::vector<dect2::sondecourse::Point>& out) {
    out.clear();
    if (!s.hasPos) return false;
    dect2::SondeLanding ld; std::vector<std::pair<double, double>> path; double groundM = 0;
    if (sondePredict40On()) {
        dect2::tawhiri::Result tw; double made = 0;
        const bool haveTw = S.predOnline && predictor().result(s.serial, tw, made) && tw.ok;
        const dect2::SondePrediction* p = sondePredict40(s, s.serial == S.selShown, haveTw ? &tw : nullptr);
        if (!p) return false;
        ld = p->legacy(); path = p->path; groundM = p->groundM;
    } else ld = landing(s);
    if (!ld.valid) return false;
    out = dect2::sondecourse::build(s.lat, s.lon, s.altM, groundM, ld.lat, ld.lon, ld.secondsLeft, path);
    return out.size() >= 2;
}

// Simple view: the map, the sonde table and the readout of the picked sonde side by side
static void command(App& a) {
    kit::modeHeader({13, "Radiosondes", live(a) ? 1 : a.engine.running() ? 2 : 0, -1000.f, a.freqMhz * 1e6});
    modepanel::panes({{"##sdcmap", tr("Map"), [&a] { mapView(a, ImGui::GetContentRegionAvail()); }, 1.3f, 260.f},
                      {"##sdctab", tr("Table"), [&a] { sondeTable(a, false); }, 1.f, 220.f},
                      {"##sdcsel", tr("Selected"), [&a] { detailCard(a); }, 0.8f, 200.f}}, 300.f);
}

extern const ModeUi kSondeUi;
const ModeUi kSondeUi = {
    .sideTitle = "SONDES",
    .tabName = "Sondes",
    .tabIcon = Ic::Pulse,
    .tab = tab,
    .receiver = receiver,
    .list = list,
    .panels = panels,
    .status = status,
    .summary = summary,
    .tuner = tuner,
    .decoder = decoder,
    .synth = synth,
    .tick = tick,
    .meters = meters,
    .command = command,
};
