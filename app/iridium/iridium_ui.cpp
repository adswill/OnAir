// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Iridium screens: the map of satellite sub-points with their recent track and the beam centres of the ring alerts, the frame
// counters and burst rates, the ring alert list, the pager messages with a text panel, the Iridium time, and a burst scatter
// (time against frequency) of the last 2 s.
#include "app.h"
#include "ui/ui_common.h"
#include "iridium_sky.h"
#include "ui/kit/mode_panel.h"
#include "ui/kit/mode_frame.h"
#include "ui/kit/session_list.h"
#include "../adsb/adsb_map.h"
#include "dect2/iridium/iridium_tel.h"
#include "dect2/export/mode_exports.h"
#include "state/results_export.h"
#include "ui/kit/mode_export_ui.h"
#include "dect2/iridium/iridium_voice.h"
#include "iridium_extra_ui.h"
#include "dect2/codec/codec_registry.h"
#include "../codec/speech_codec_ui.h"
#include "../voice/voice_clips_ui.h"
#include "../state/recdir.h"
#include <algorithm>
#include <filesystem>
#include <cmath>
#include <cstring>
#include <ctime>
#include <map>

namespace {

using dect2::IridiumTelemetry;

struct State {
    bool loaded = false;
    int view = 0;                    // 0 map, 1 messages, 2 ring alerts, 3 bursts, 4 calls, 5 ACARS, 6 packets, 7 pager (iridium_extra_ui.cpp)
    bool record = true;              // save each ended call as a WAV
    int listen = 0;                  // voice: -1 off, 0 first call with sound, else the call id
    int selSat = -1;                 // the selected satellite, -1 = none
    int selMsg = -1;                 // index into messages, newest = 0
    adsbmap::View map;
    bool mapFollow = true;           // the map fits the satellites until the user moves it
    float thrDb = 13.f;
    double pushedCenter = 0;
    float pushedThr = -1;
    char bitsName[256] = "output.bits";   // iridium-toolkit file, in the recordings folder unless a full path is typed
    std::string bitsErr;
    bool netOn = false, netTcp = false, autoTried = false, fileAuto = false;   // live copy of the RAW lines to host:port
    char netHost[64] = "127.0.0.1";
    int netPort = 4242;
    std::string netErr;
    char unkName[256] = "iridium_unknown.txt";   // unknown-burst log, in the recordings folder unless a full path is typed
    std::string unkErr;
    bool unkOn = false, unkClips = true, unkTried = false;
    int unkCapMb = 450;
};
State S;

bool live(const App& a) { return a.rx.standard == 20; }   // the engine reports its standard code minus one

void loadState() {
    if (S.loaded) return;
    S.loaded = true;
    plat::Prefs& d = plat::prefs();
    S.map.zoom = (int)d.getI("iridiumZoom", 4);
    S.thrDb = (float)d.getD("iridiumThr", 13.0);
    const std::string bn = d.getS("iridiumBitsName", "output.bits");
    snprintf(S.bitsName, sizeof S.bitsName, "%s", bn.empty() ? "output.bits" : bn.c_str());
    S.record = d.getI("iridiumRecord", 1) != 0;
    S.netOn = d.getI("iridiumNetOn", 0) != 0;
    S.netTcp = d.getI("iridiumNetTcp", 0) != 0;
    S.fileAuto = d.getI("iridiumBitsOn", 0) != 0;
    S.netPort = (int)d.getI("iridiumNetPort", 4242);
    const std::string un = d.getS("iridiumUnkName", "iridium_unknown.txt");
    snprintf(S.unkName, sizeof S.unkName, "%s", un.empty() ? "iridium_unknown.txt" : un.c_str());
    S.unkOn = d.getI("iridiumUnkOn", 0) != 0;
    S.unkClips = d.getI("iridiumUnkClips", 1) != 0;
    S.unkCapMb = (int)std::max<int64_t>(1, d.getI("iridiumUnkCapMb", 450));
    const std::string nh = d.getS("iridiumNetHost", "127.0.0.1");
    snprintf(S.netHost, sizeof S.netHost, "%s", nh.empty() ? "127.0.0.1" : nh.c_str());
}

ImU32 satColour(int id, float alpha = 1.f) {
    static const int c[8][3] = {{90, 170, 245}, {240, 160, 70}, {120, 210, 120}, {230, 100, 110}, {190, 140, 240}, {80, 205, 200}, {240, 210, 90}, {200, 200, 205}};
    const int* k = c[(id < 0 ? 0 : id) % 8];
    return IM_COL32(k[0], k[1], k[2], (int)(255 * alpha));
}

std::string utcText(double unixSec, bool date) {
    const time_t s = (time_t)std::floor(unixSec);
    struct tm g;
#ifdef _WIN32
    gmtime_s(&g, &s);
#else
    gmtime_r(&s, &g);
#endif
    char b[40];
    if (date) snprintf(b, sizeof b, "%04d-%02d-%02d %02d:%02d:%02d", g.tm_year + 1900, g.tm_mon + 1, g.tm_mday, g.tm_hour, g.tm_min, g.tm_sec);
    else snprintf(b, sizeof b, "%02d:%02d:%02d", g.tm_hour, g.tm_min, g.tm_sec);
    return b;
}

std::string ageText(double s) {
    char b[24];
    if (s < 90) snprintf(b, sizeof b, "%.0f s", std::max(0.0, s));
    else if (s < 5400) snprintf(b, sizeof b, "%.0f min", s / 60);
    else snprintf(b, sizeof b, "%.1f h", s / 3600);
    return b;
}

const dect2::IridiumSatInfo* findSat(const IridiumTelemetry& t, int id) {
    for (const auto& s : t.sats) if (s.id == id) return &s;
    return nullptr;
}

void kvLine(App& a, const char* k, const char* v, float col = 110) {
    ImGui::TextDisabled("%s", k); kvColumn(col * gUi);   // a narrow pane: the column moves left and the value wraps
    ImGui::PushFont(a.mono, 0); ImGui::PushTextWrapPos(0); ImGui::TextUnformatted(v); ImGui::PopTextWrapPos(); ImGui::PopFont();
}

// ---------------------------------------------------------------- the map

void mapView(App& a, ImVec2 size) {
    const IridiumTelemetry& t = a.rx.iridium;
    const bool on = live(a);
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    if (S.mapFollow && on) {   // fit the satellite sub-points and beam centres, until the user moves the map
        double la0 = 90, la1 = -90, lo0 = 180, lo1 = -180; int n = 0;
        for (const auto& p : t.positions) { la0 = std::min(la0, (double)p.lat); la1 = std::max(la1, (double)p.lat); lo0 = std::min(lo0, (double)p.lon); lo1 = std::max(lo1, (double)p.lon); n++; }
        if (n) {
            S.map.lat = (la0 + la1) / 2; S.map.lon = (lo0 + lo1) / 2;
            const double span = std::max(2.0, std::max(lo1 - lo0, (la1 - la0) * 1.4));
            S.map.zoom = std::max(2, std::min(8, (int)std::floor(std::log2(0.7 * size.x * 360.0 / (256.0 * span)))));
        }
    }
    const double lat0 = S.map.lat, lon0 = S.map.lon; const int zoom0 = S.map.zoom;
    adsbmap::draw(S.map, size);
    if (S.map.lat != lat0 || S.map.lon != lon0 || S.map.zoom != zoom0) S.mapFollow = false;   // panned or zoomed (the wheel at the centre moves nothing)
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(p0, ImVec2(p0.x + size.x, p0.y + size.y), true);
    ImVec2 click; const bool clicked = adsbmap::clickedAt(click);
    int hit = -1; float best = 16 * gUi;
    if (on) {
        // beam centres first (small dots), then the satellite tracks, then the satellites
        for (const auto& p : t.positions) {
            if (p.satellite) continue;
            const float age = (float)(t.timeSec - p.time);
            const float al = std::max(0.25f, 1.f - age / 120.f);
            dl->AddCircleFilled(adsbmap::project(p.lat, p.lon), 2.5f * gUi, satColour(p.sat, 0.6f * al));
            if (age < 120.f) {   // approximate spot-beam footprint, about 400 km across, fading out with age
                const ImVec2 c0 = adsbmap::project(p.lat, p.lon), c1 = adsbmap::project(std::min(85.f, p.lat + 1.8f), p.lon);
                const float r = std::hypot(c1.x - c0.x, c1.y - c0.y);
                if (r > 2.f) dl->AddCircle(c0, r, satColour(p.sat, 0.45f * (1.f - age / 120.f)), 48, 1.f);
            }
        }
        std::map<int, std::vector<ImVec2>> tracks;
        for (const auto& p : t.positions) if (p.satellite) tracks[p.sat].push_back(adsbmap::project(p.lat, p.lon));
        for (const auto& [id, v] : tracks) {
            for (size_t i = 1; i < v.size(); i++) dl->AddLine(v[i - 1], v[i], satColour(id, 0.5f), 1.5f);
        }
        for (const auto& s : t.sats) {
            if (!s.hasPos) continue;
            const ImVec2 q = adsbmap::project(s.lat, s.lon);
            const bool sel = s.id == S.selSat;
            const float r = (sel ? 7.f : 6.f) * gUi;
            const ImVec2 d[4] = {{q.x, q.y - r}, {q.x + r, q.y}, {q.x, q.y + r}, {q.x - r, q.y}};
            dl->AddConvexPolyFilled(d, 4, satColour(s.id));
            dl->AddPolyline(d, 4, sel ? IM_COL32(255, 255, 255, 255) : IM_COL32(0, 0, 0, 160), ImDrawFlags_Closed, sel ? 1.6f : 1.f);
            if (adsbmap::labelsAt(S.map.zoom, sel)) {
            char b[16]; snprintf(b, sizeof b, "SV%03d", s.id);
            const ImVec2 lp(q.x + 10 * gUi, q.y - ImGui::GetTextLineHeight() * 0.5f);
            const ImVec2 ts = ImGui::CalcTextSize(b);
            dl->AddRectFilled(ImVec2(lp.x - 3 * gUi, lp.y - 1), ImVec2(lp.x + ts.x + 3 * gUi, lp.y + ts.y + 1), IM_COL32(10, 12, 14, 200), 2.f);
            dl->AddText(lp, IM_COL32(235, 238, 240, 255), b);
            }
            const float dd = std::hypot(q.x - click.x, q.y - click.y);
            if (clicked && dd < best) { best = dd; hit = s.id; }
        }
    }
    if (clicked) S.selSat = hit;
    dl->PopClipRect();
    ImGui::SetCursorScreenPos(ImVec2(p0.x + 8 * gUi, p0.y + 8 * gUi));
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.06f, 0.07f, 0.08f, 0.85f));
    if (ImGui::Button("+", ImVec2(26 * gUi, 0))) { S.map.zoom = std::min(adsbmap::kMaxZoom, S.map.zoom + 1); S.mapFollow = false; } if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Zoom in"));
    ImGui::SameLine(0, 2 * gUi);
    if (ImGui::Button("-", ImVec2(26 * gUi, 0))) { S.map.zoom = std::max(adsbmap::kMinZoom, S.map.zoom - 1); S.mapFollow = false; } if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Zoom out"));
    ImGui::SameLine(0, 6 * gUi);
    if (ImGui::Button(tr("fit"))) S.mapFollow = true;
    ImGui::PopStyleColor();
    ImGui::SameLine(0, 6 * gUi);
    adsbmap::tileControls("never a position");
    plat::prefs().setI("iridiumZoom", S.map.zoom);
    int withPos = 0;
    if (on) for (const auto& s : t.sats) if (s.hasPos) withPos++;
    ImGui::SetCursorScreenPos(ImVec2(p0.x + 8 * gUi, p0.y + size.y - ImGui::GetTextLineHeight() - 6 * gUi));
    if (!on) adsbmap::legend(size.x, "start the receiver");
    else if (!withPos) adsbmap::legend(size.x, "no satellite positions yet (they come in ring alerts)");
    else adsbmap::legend(size.x, "%d of %zu satellites with a position; dots: beam centres", withPos, t.sats.size());
    ImGui::SetCursorScreenPos(ImVec2(p0.x, p0.y + size.y));
    ImGui::Dummy(ImVec2(0, 0));   // an item after SetCursorScreenPos: ImGui otherwise reports "extend window/parent boundaries"
}

// ---------------------------------------------------------------- panels

void timeBox(App& a) {
    const IridiumTelemetry& t = a.rx.iridium;
    { ImGui::PushTextWrapPos(0); ImGui::TextDisabled("Iridium time (IBC)"); ImGui::PopTextWrapPos(); }
    ImGui::PushFont(a.mono, 0);
    if (t.hasTime) { ImGui::PushTextWrapPos(0); ImGui::TextColored(pal::heading(), "%s UTC", utcText(t.iridiumUtc, true).c_str()); ImGui::PopTextWrapPos(); }   // the time wraps in a narrow pane
    else ImGui::TextDisabled("not heard yet");
    ImGui::PopFont();
}

void satTable(App& a, bool compact) {
    const IridiumTelemetry& t = a.rx.iridium;
    const int cols = compact ? 3 : 6;
    if (!ImGui::BeginTable(compact ? "##iri_ss" : "##iri_sf", cols, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit,
                           ImVec2(0, compact ? ImGui::GetContentRegionAvail().y : std::min(ImGui::GetContentRegionAvail().y, 220 * gUi)))) return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("Sat", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn("Frames");
    if (!compact) { ImGui::TableSetupColumn("Beams"); ImGui::TableSetupColumn("Offset kHz"); ImGui::TableSetupColumn("Position"); }
    ImGui::TableSetupColumn("Heard");
    ImGui::TableHeadersRow();
    std::vector<const dect2::IridiumSatInfo*> rows;
    for (const auto& s : t.sats) rows.push_back(&s);
    std::stable_sort(rows.begin(), rows.end(), [](auto* x, auto* y) { return x->lastHeard > y->lastHeard; });
    for (const auto* s : rows) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::PushID(s->id);
        const ImVec2 c = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(c.x + 4 * gUi, c.y + ImGui::GetTextLineHeight() * 0.5f), 3.f * gUi, satColour(s->id));
        ImGui::SetCursorScreenPos(ImVec2(c.x + 12 * gUi, c.y));
        char b[48]; snprintf(b, sizeof b, "SV%03d", s->id);
        if (ImGui::Selectable(b, s->id == S.selSat, ImGuiSelectableFlags_SpanAllColumns)) S.selSat = s->id;
        ImGui::PopID();
        ImGui::TableNextColumn(); ImGui::Text("%llu", (unsigned long long)s->frames);
        if (!compact) {
            ImGui::TableNextColumn(); ImGui::Text("%zu", s->beams.size());
            ImGui::TableNextColumn(); ImGui::Text("%+.2f", s->freqOffsetHz / 1e3);
            ImGui::TableNextColumn();
            if (s->hasPos) ImGui::Text("%.2f, %.2f", s->lat, s->lon); else ImGui::TextDisabled("-");
        }
        ImGui::TableNextColumn(); ImGui::TextUnformatted(ageText(t.timeSec - s->lastHeard).c_str());
    }
    if (rows.empty()) { ImGui::TableNextRow(); ImGui::TableNextColumn(); ImGui::TextDisabled("none heard"); }
    ImGui::EndTable();
}

void satDetail(App& a) {
    const IridiumTelemetry& t = a.rx.iridium;
    const dect2::IridiumSatInfo* s = live(a) ? findSat(t, S.selSat) : nullptr;
    if (!s) { ImGui::TextDisabled("click a satellite"); return; }
    char b[160];
    ImGui::TextColored(pal::heading(), "Satellite %d", s->id);
    snprintf(b, sizeof b, "%llu", (unsigned long long)s->frames); kvLine(a, "frames", b);
    snprintf(b, sizeof b, "%+.0f Hz", s->freqOffsetHz); kvLine(a, "offset", b);
    if (s->hasPos) { snprintf(b, sizeof b, "%.3f, %.3f, %.0f km", s->lat, s->lon, s->altKm); kvLine(a, "sub-point", b); }
    std::string beams;
    for (int bm : s->beams) { if (!beams.empty()) beams += ' '; beams += std::to_string(bm); }
    ImGui::TextDisabled("beams"); kvColumn(110 * gUi);
    ImGui::PushFont(a.mono, 0); ImGui::TextWrapped("%s", beams.empty() ? "-" : beams.c_str()); ImGui::PopFont();
    kvLine(a, "last heard", (ageText(t.timeSec - s->lastHeard) + " ago").c_str());
}

void counters(App& a) {
    const IridiumTelemetry& t = a.rx.iridium;
    char b[96];
    // short lines: this sits in a narrow column next to the map
    snprintf(b, sizeof b, "%.0f/s", t.burstsPerSec); kvLine(a, "bursts", b);
    snprintf(b, sizeof b, "%.0f/s", t.uwPerSec); kvLine(a, "unique word", b);
    snprintf(b, sizeof b, "%.0f/s, %.0f %% sure", t.framesPerSec, t.confidence); kvLine(a, "frames", b);
    snprintf(b, sizeof b, "%llu down, %llu up", (unsigned long long)t.downlink, (unsigned long long)t.uplink); kvLine(a, "totals", b);
    snprintf(b, sizeof b, "%llu", (unsigned long long)t.dropped); kvLine(a, "dropped", b);
    // four label-count pairs a row, fewer when the column is too narrow for them (a count ran past its cell)
    float cell = 0;
    for (int k = 0; k < dect2::kIridiumTypeSlots; k++) cell = std::max(cell, ImGui::CalcTextSize(dect2::iridiumTypeLabel(k)).x);
    ImGui::PushFont(a.mono, 0); cell += ImGui::CalcTextSize("00000").x; ImGui::PopFont();
    cell += ImGui::GetStyle().ItemSpacing.x + 2 * ImGui::GetStyle().CellPadding.x;
    const int perRow = std::clamp((int)(ImGui::GetContentRegionAvail().x / std::max(1.f, cell)), 1, 4);
    if (ImGui::BeginTable("##iri_cnt", perRow, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchSame)) {
        int col = 0;
        for (int i = 1; i <= dect2::kIridiumTypeSlots; i++) {
            const int k = i % dect2::kIridiumTypeSlots;   // "other" last
            if (col % perRow == 0) ImGui::TableNextRow();
            ImGui::TableNextColumn(); col++;
            ImGui::TextDisabled("%s", dect2::iridiumTypeLabel(k)); ImGui::SameLine();
            ImGui::PushFont(a.mono, 0); ImGui::Text("%llu", (unsigned long long)t.typeCount[k]); ImGui::PopFont();
        }
        ImGui::EndTable();
    }
    codecHelpButton(CodecHelp::IridiumAmbe);
    ImGui::SameLine();
    ImGui::TextWrapped("Voice slots are grouped into calls (Calls view); sound needs your own codec plug-in.");
}

// ---------------------------------------------------------------- voice calls
// The call table, the Listen selector and the codec status. Unverified without real recordings: see core/include/dect2/iridium/iridium_voice.h.
void callsView(App& a) {
    const IridiumTelemetry& t = a.rx.iridium;
    appcodec::voiceCodecLine("iridium", "AMBE-family (Iridium)");
    ImGui::SameLine(); codecHelpButton(CodecHelp::IridiumAmbe);
    appcodec::codecNoticePrompt("iridium");
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("Listen"); ImGui::SameLine(0, 5 * gUi);
    ImGui::SetNextItemWidth(std::min(170 * gUi, ImGui::GetContentRegionAvail().x));
    char cur[40];
    if (S.listen < 0) snprintf(cur, sizeof cur, "Off"); else if (S.listen == 0) snprintf(cur, sizeof cur, "First call with sound"); else snprintf(cur, sizeof cur, "Call %d", S.listen);
    if (ImGui::BeginCombo("##irlisten", cur)) {
        if (ImGui::Selectable("Off", S.listen < 0)) S.listen = -1;
        if (ImGui::Selectable("First call with sound", S.listen == 0)) S.listen = 0;
        for (auto it = t.calls.rbegin(); it != t.calls.rend(); ++it) {
            char l[48]; snprintf(l, sizeof l, "Call %d  %.4f MHz %s", it->id, it->freqHz / 1e6, it->downlink ? "down" : "up");
            if (ImGui::Selectable(l, S.listen == it->id)) S.listen = it->id;
        }
        ImGui::EndCombo();
    }
    ImGui::TextWrapped("Each call is saved as a WAV file in the recordings folder when it ends and the plug-in produced sound. Frames that fail their checks, or that the plug-in refuses, are listed as not readable and stay silent. Encrypted or scrambled traffic is never decoded.");
    if (ImGui::Checkbox("Record calls##irrec", &S.record)) plat::prefs().setI("iridiumRecord", S.record ? 1 : 0);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("One WAV per call, written when the call ends (needs the codec plug-in).");
    ImGui::SameLine(); kit::recordingsButton("iri");
    {   // a call that has no sound says why (no codec, a plug-in that returns silence, a write error) instead of silently saving nothing
        std::string why;
        for (auto it = t.calls.rbegin(); it != t.calls.rend() && why.empty(); ++it) why = it->warning;
        if (!why.empty()) ImGui::TextColored(ImVec4(0.95f, 0.7f, 0.2f, 1), "%s", why.c_str());
    }
    const float tableH = std::max(120.f * gUi, ImGui::GetContentRegionAvail().y - 250.f * gUi);
    const bool tableOpen = ImGui::BeginTable("##iri_calls", 12, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit, ImVec2(0, tableH));
    if (tableOpen) {
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("#"); ImGui::TableSetupColumn("Time"); ImGui::TableSetupColumn("MHz"); ImGui::TableSetupColumn("Dir");
    ImGui::TableSetupColumn("Length"); ImGui::TableSetupColumn("Sat"); ImGui::TableSetupColumn("Beam");
    ImGui::TableSetupColumn("Frames"); ImGui::TableSetupColumn("Level"); ImGui::TableSetupColumn("Mute"); ImGui::TableSetupColumn("Solo");
    ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableHeadersRow();
    for (auto it = t.calls.rbegin(); it != t.calls.rend(); ++it) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn(); ImGui::Text("%d", it->id);
        ImGui::TableNextColumn();
        if (t.hasTime) ImGui::TextUnformatted(utcText(t.iridiumUtc - (t.timeSec - it->start), false).c_str()); else ImGui::Text("%.1f s", it->start);
        ImGui::TableNextColumn(); ImGui::Text("%.4f", it->freqHz / 1e6);
        ImGui::TableNextColumn(); ImGui::TextUnformatted(it->downlink ? "down" : "up");
        ImGui::TableNextColumn(); ImGui::Text("%.1f s", it->last - it->start + 0.09);
        ImGui::TableNextColumn(); if (it->sat >= 0) ImGui::Text("%d", it->sat); else ImGui::TextDisabled("-");
        ImGui::TableNextColumn(); if (it->beam >= 0) ImGui::Text("%d", it->beam); else ImGui::TextDisabled("-");
        ImGui::TableNextColumn(); ImGui::Text("%u/%u", it->readable, it->frames);
        ImGui::TableNextColumn(); ImGui::ProgressBar(it->audible ? it->level : 0.f, ImVec2(50 * gUi, 0), "");
        {
            char id[24]; bool m = it->mute, so = it->solo;
            ImGui::TableNextColumn(); snprintf(id, sizeof id, "##irm%d", it->id);
            if (ImGui::Checkbox(id, &m)) a.engine.iridium().voice().setMute(it->id, m);
            ImGui::TableNextColumn(); snprintf(id, sizeof id, "##irs%d", it->id);
            if (ImGui::Checkbox(id, &so)) a.engine.iridium().voice().setSolo(it->id, so);
        }
        ImGui::TableNextColumn();
        ImGui::Text("%s%s", it->active ? "live, " : "", it->status.c_str());
        if (!it->warning.empty() && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", it->warning.c_str());
        if (!it->file.empty()) { ImGui::SameLine(); ImGui::TextDisabled("(saved)"); if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", it->file.c_str()); }
    }
    if (t.calls.empty()) { ImGui::TableNextRow(); ImGui::TableNextColumn(); ImGui::TextDisabled("no voice calls heard"); }
    ImGui::EndTable();
    }
    std::vector<dect2::voice::Clip> fresh;   // the saved calls, with what this mode knows about them
    for (const auto& c : t.calls) {
        if (c.file.empty()) continue;
        dect2::voice::Clip k;
        char lab[96];
        snprintf(lab, sizeof lab, "%.4f MHz %s%s%s", c.freqHz / 1e6, c.downlink ? "down" : "up", c.sat >= 0 ? ", sat " : "", c.sat >= 0 ? std::to_string(c.sat).c_str() : "");
        k.path = c.file; k.mode = "iridium"; k.label = lab; k.seconds = c.audioSec;
        k.wallStart = c.wallEnd > 0 ? c.wallEnd - int64_t(c.audioSec) : 0;
        fresh.push_back(std::move(k));
    }
    voiceclips::panel(a, "iridium", "iriclips", recordingsDir(), "iridium-call-", fresh);
}

// ---------------------------------------------------------------- burst scatter

void scatter(App& a, ImVec2 size, bool legend = true) {
    const IridiumTelemetry& t = a.rx.iridium;
    const ImVec2 p0 = ImGui::GetCursorScreenPos(), p1(p0.x + size.x, p0.y + size.y);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p0, p1, IM_COL32(14, 16, 18, 255), 3.f);
    const float lm = 64 * gUi, bm = ImGui::GetTextLineHeight() + 6 * gUi;
    const ImVec2 q0(p0.x + lm, p0.y + 6 * gUi), q1(p1.x - 8 * gUi, p1.y - bm);
    const double half = (t.inputRate > 0 ? t.inputRate : 10e6) / 2e3;   // kHz
    const double c = t.centerMhz > 0 ? t.centerMhz : 1622.0;
    // frequency lines every 1 MHz (or 0.25 MHz on narrow captures), labelled in absolute MHz
    const double step = half > 1500 ? 1000 : 250;
    for (double f = std::ceil((c * 1e3 - half) / step) * step; f <= c * 1e3 + half; f += step) {
        const float y = (float)(q1.y - (f - (c * 1e3 - half)) / (2 * half) * (q1.y - q0.y));
        dl->AddLine(ImVec2(q0.x, y), ImVec2(q1.x, y), IM_COL32(50, 54, 58, 255));
        char b[24]; snprintf(b, sizeof b, "%.2f", f / 1e3);
        dl->AddText(ImVec2(p0.x + 4 * gUi, y - ImGui::GetTextLineHeight() * 0.5f), IM_COL32(150, 154, 158, 255), b);
    }
    // the simplex band (ring alerts, pager messages)
    for (double f : {1626.0, 1626.5}) {
        const double k = (f * 1e3 - (c * 1e3 - half)) / (2 * half);
        if (k < 0 || k > 1) continue;
        const float y = (float)(q1.y - k * (q1.y - q0.y));
        dl->AddLine(ImVec2(q0.x, y), ImVec2(q1.x, y), IM_COL32(120, 100, 50, 255));
    }
    for (int s = 0; s <= 2; s++) {
        const float x = q1.x - s / 2.f * (q1.x - q0.x);
        char b[16]; snprintf(b, sizeof b, s ? "-%d s" : "now", s);
        dl->AddText(ImVec2(std::min(x, q1.x - ImGui::CalcTextSize(b).x), q1.y + 3 * gUi), IM_COL32(150, 154, 158, 255), b);
    }
    static const ImU32 kc[3] = {IM_COL32(110, 114, 120, 200), IM_COL32(240, 180, 70, 230), IM_COL32(100, 210, 120, 255)};
    if (live(a)) {
        for (const auto& d : t.scatter) {
            const float x = q1.x - std::min(2.f, std::max(0.f, d.age)) / 2.f * (q1.x - q0.x);
            const float y = (float)(q1.y - (d.freqKHz + half) / (2 * half) * (q1.y - q0.y));
            if (y < q0.y || y > q1.y) continue;
            dl->AddRectFilled(ImVec2(x - 1.5f * gUi, y - 1.5f * gUi), ImVec2(x + 1.5f * gUi, y + 1.5f * gUi), kc[d.kind > 2 ? 2 : d.kind]);
        }
    }
    if (!legend) { ImGui::SetCursorScreenPos(p0); ImGui::Dummy(size); return; }
    ImGui::SetCursorScreenPos(ImVec2(q0.x + 6 * gUi, q0.y + 2 * gUi));
    ImGui::TextColored(ImVec4(0.43f, 0.45f, 0.47f, 1), "found"); ImGui::SameLine();
    ImGui::TextColored(ImVec4(0.94f, 0.7f, 0.27f, 1), "unique word"); ImGui::SameLine();
    ImGui::TextColored(ImVec4(0.39f, 0.82f, 0.47f, 1), "frame decoded"); ImGui::SameLine();
    ImGui::TextDisabled(live(a) ? "  amber lines: simplex channels" : "  start the receiver");
    ImGui::SetCursorScreenPos(ImVec2(p0.x, p1.y));
    ImGui::Dummy(ImVec2(size.x, 0));
}

// ---------------------------------------------------------------- lists

void ringAlerts(App& a) {
    const IridiumTelemetry& t = a.rx.iridium;
    { ImGui::PushTextWrapPos(0); ImGui::TextDisabled("%zu ring alerts kept, %llu TMSIs paged in all (per-beam counts are on the Pager tab)", t.ringAlerts.size(), (unsigned long long)t.pagedTotal); ImGui::PopTextWrapPos(); }
    {
        static std::string note, geoNote;
        resexp::Table x; x.cols = {"time", "sat", "beam", "lat", "lon", "alt_km", "paged", "frequency_hz"};
        for (const auto& r : t.ringAlerts) {
            const double ut = t.hasTime ? t.iridiumUtc - (t.timeSec - r.time) : 0;
            x.add({ut > 0 ? dect2::xport::isoUtc(ut) : "", resexp::num(r.time, 1), std::to_string(r.sat), std::to_string(r.beam),
                   r.hasPos ? resexp::num(r.lat, 6) : "", r.hasPos ? resexp::num(r.lon, 6) : "", r.hasPos ? resexp::num(r.altKm, 0) : "", std::to_string(r.paged), resexp::num(r.freqHz, 0)}, ut);
        }
        resexp::saveButton(x, "iridium_ring_alerts", note, "svirira");
        ImGui::SameLine();
        const char* tip = tr("Every ring alert with a position as a point, for Google Earth (KML) or a GPS app (GPX)");
        kit::exportButton(tr("Positions KML..."), tip, "iridium-ring-alerts", ".kml", [&] { const auto g = dect2::xport::iridiumGeo(t.ringAlerts); return dect2::xport::toKml(g.points, g.tracks, "Iridium"); }, geoNote);
        ImGui::SameLine();
        kit::exportButton(tr("Positions GPX..."), tip, "iridium-ring-alerts", ".gpx", [&] { const auto g = dect2::xport::iridiumGeo(t.ringAlerts); return dect2::xport::toGpx(g.points, g.tracks, "Iridium"); }, geoNote);
        if (!note.empty()) { ImGui::SameLine(); ImGui::TextDisabled("%s", note.c_str()); }
        if (!geoNote.empty()) { ImGui::SameLine(); ImGui::TextDisabled("%s", geoNote.c_str()); }
    }
    if (!ImGui::BeginTable("##iri_ra", 7, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit, ImVec2(0, ImGui::GetContentRegionAvail().y))) return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("Time"); ImGui::TableSetupColumn("Sat"); ImGui::TableSetupColumn("Beam"); ImGui::TableSetupColumn("Position", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn("Alt km"); ImGui::TableSetupColumn("Paged"); ImGui::TableSetupColumn("MHz");
    ImGui::TableHeadersRow();
    for (auto it = t.ringAlerts.rbegin(); it != t.ringAlerts.rend(); ++it) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        if (t.hasTime) ImGui::TextUnformatted(utcText(t.iridiumUtc - (t.timeSec - it->time), false).c_str()); else ImGui::Text("%.1f s", it->time);
        ImGui::TableNextColumn(); ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(satColour(it->sat)), "%d", it->sat);
        ImGui::TableNextColumn(); ImGui::Text("%d", it->beam);
        ImGui::TableNextColumn(); if (it->hasPos) ImGui::Text("%.3f, %.3f", it->lat, it->lon); else ImGui::TextDisabled("-");
        ImGui::TableNextColumn(); if (it->hasPos) ImGui::Text("%.0f", it->altKm); else ImGui::TextDisabled("-");
        ImGui::TableNextColumn(); ImGui::Text("%d", it->paged);
        ImGui::TableNextColumn(); ImGui::Text("%.4f", it->freqHz / 1e6);
    }
    if (t.ringAlerts.empty()) { ImGui::TableNextRow(); ImGui::TableNextColumn(); ImGui::TextDisabled("none yet"); }
    ImGui::EndTable();
}

void messages(App& a, float W, float H) {
    const IridiumTelemetry& t = a.rx.iridium;
    const float lw = std::min(460.f * gUi, W * 0.5f);
    ImGui::BeginChild("##iri_ml", ImVec2(lw, H));
    // what this list shows: pager messages (with ACARS below once it is heard), or ACARS only
    static int show = -1;
    if (show < 0) show = plat::prefs().getI("iriMainShow", 0);
    if (ImGui::RadioButton(tr("Pager"), show == 0)) { show = 0; plat::prefs().setI("iriMainShow", 0); }
    ImGui::SameLine();
    if (ImGui::RadioButton(tr("ACARS"), show == 1)) { show = 1; plat::prefs().setI("iriMainShow", 1); }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Show the ACARS messages carried in short burst data here instead of the pager messages"));
    if (show == 1) {
        { ImGui::PushTextWrapPos(0); ImGui::TextDisabled(tr("ACARS in short burst data (%llu packets)"), (unsigned long long)t.sbdPackets); ImGui::PopTextWrapPos(); }
        if (ImGui::BeginTable("##iri_ac_main", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit, ImVec2(0, ImGui::GetContentRegionAvail().y))) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn(tr("Time")); ImGui::TableSetupColumn(tr("Flight")); ImGui::TableSetupColumn(tr("Reg")); ImGui::TableSetupColumn(tr("Label"));
            ImGui::TableSetupColumn(tr("Text"), ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableHeadersRow();
            for (auto it = t.acars.rbegin(); it != t.acars.rend(); ++it) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn(); ImGui::TextUnformatted(it->wall ? utcText((double)it->wall, false).c_str() : "");
                ImGui::TableNextColumn(); ImGui::TextUnformatted(it->flight.c_str());
                ImGui::TableNextColumn(); ImGui::TextUnformatted(it->reg.c_str());
                ImGui::TableNextColumn(); ImGui::TextUnformatted(it->label.c_str());
                ImGui::TableNextColumn(); ImGui::TextUnformatted(it->text.c_str());
            }
            if (t.acars.empty()) { ImGui::TableNextRow(); ImGui::TableNextColumn(); ImGui::TextDisabled("%s", tr("none yet")); }
            ImGui::EndTable();
        }
        ImGui::EndChild();
        ImGui::SameLine();
        ImGui::BeginChild("##iri_mt", ImVec2(0, H), ImGuiChildFlags_Borders);
        { ImGui::PushTextWrapPos(0); ImGui::TextDisabled("%s", tr("The ACARS screen (Iridium tabs) has the filters, the aircraft list and copy / save.")); ImGui::PopTextWrapPos(); }
        ImGui::EndChild();
        return;
    }
    { ImGui::PushTextWrapPos(0); ImGui::TextDisabled("Pager messages (MSG)"); ImGui::PopTextWrapPos(); }
    const float tableH = t.acars.empty() ? ImGui::GetContentRegionAvail().y : ImGui::GetContentRegionAvail().y * 0.6f;
    if (ImGui::BeginTable("##iri_msg", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit, ImVec2(0, tableH))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Time"); ImGui::TableSetupColumn("RIC"); ImGui::TableSetupColumn("Seq"); ImGui::TableSetupColumn("Text", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();
        const int n = (int)t.messages.size();
        for (int i = 0; i < n; i++) {
            const auto& m = t.messages[n - 1 - i];
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::PushID(i);
            const std::string tm = t.hasTime ? utcText(t.iridiumUtc - (t.timeSec - m.time), false) : std::to_string((int)m.time) + " s";
            if (ImGui::Selectable(tm.c_str(), S.selMsg == i, ImGuiSelectableFlags_SpanAllColumns)) S.selMsg = i;
            ImGui::PopID();
            ImGui::TableNextColumn(); ImGui::Text("%d", m.ric);
            ImGui::TableNextColumn(); ImGui::Text("%d", m.seq);
            ImGui::TableNextColumn();
            if (m.complete) ImGui::TextUnformatted(m.text.c_str()); else ImGui::TextDisabled("%s (incomplete)", m.text.c_str());
        }
        if (!n) { ImGui::TableNextRow(); ImGui::TableNextColumn(); ImGui::TextDisabled("none yet"); }
        ImGui::EndTable();
    }
    if (!t.acars.empty()) {
        { ImGui::PushTextWrapPos(0); ImGui::TextDisabled("ACARS in short burst data (%llu packets)", (unsigned long long)t.sbdPackets); ImGui::PopTextWrapPos(); }
        if (ImGui::BeginTable("##iri_ac", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit, ImVec2(0, ImGui::GetContentRegionAvail().y))) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("Dir"); ImGui::TableSetupColumn("Reg"); ImGui::TableSetupColumn("Label"); ImGui::TableSetupColumn("Text", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableHeadersRow();
            for (auto it = t.acars.rbegin(); it != t.acars.rend(); ++it) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn(); ImGui::TextUnformatted(it->downlink ? "down" : "up");
                ImGui::TableNextColumn(); ImGui::TextUnformatted(it->reg.c_str());
                ImGui::TableNextColumn(); ImGui::TextUnformatted(it->label.c_str());
                ImGui::TableNextColumn(); ImGui::TextUnformatted(it->text.c_str());
            }
            ImGui::EndTable();
        }
    }
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("##iri_mt", ImVec2(0, H), ImGuiChildFlags_Borders);
    const int n = (int)t.messages.size();
    if (S.selMsg < 0 || S.selMsg >= n) {
        { ImGui::PushTextWrapPos(0); ImGui::TextDisabled(n ? "click a message" : live(a) ? "no pager messages yet" : "start the receiver"); ImGui::PopTextWrapPos(); }
    } else {
        const auto& m = t.messages[n - 1 - S.selMsg];
        ImGui::TextColored(pal::heading(), "Message to %d", m.ric);
        char b[64];
        snprintf(b, sizeof b, "%d", m.seq); kvLine(a, "sequence", b, 90);
        kvLine(a, "complete", m.complete ? "yes" : "no, parts missing", 90);
        if (t.hasTime) kvLine(a, "time", (utcText(t.iridiumUtc - (t.timeSec - m.time), true) + " UTC").c_str(), 90);
        ImGui::Separator();
        ImGui::PushFont(a.mono, 0); ImGui::TextWrapped("%s", m.text.c_str()); ImGui::PopFont();
        if (ImGui::SmallButton("copy")) ImGui::SetClipboardText(m.text.c_str());
    }
    ImGui::EndChild();
}

// ---------------------------------------------------------------- the analysis row

// bursts against time and frequency, frames by type, the newest pager message
void panels(App& a) {
    const IridiumTelemetry& t = a.rx.iridium;
    const bool on = live(a);
    const float W = ImGui::GetContentRegionAvail().x, H = ImGui::GetContentRegionAvail().y;
    const float gap = 12 * gUi, colW = std::max(120.f, (W - 3 * gap) / 3.f), plotH = std::max(60.f, H - ImGui::GetTextLineHeightWithSpacing() - 6);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + gap * 0.5f);
    ImGui::BeginGroup();
    captionFit(colW, "Bursts, last 2 s (green: frame decoded)");   // the captions are never wider than their plots
    scatter(a, ImVec2(colW, plotH), false);
    ImGui::EndGroup();
    ImGui::SameLine(0, gap);
    ImGui::BeginGroup();
    captionFit(colW, "Frames by type");
    {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton("##irtypes", ImVec2(colW, plotH));
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const int nb = dect2::kIridiumTypeSlots;
        uint64_t mx = 1;
        if (on) for (int i = 0; i < nb; i++) mx = std::max(mx, t.typeCount[i]);
        const float bw = colW / nb, base = p.y + plotH - 14 * gUi;
        for (int i = 0; i < nb; i++) {
            const int k = (i + 1) % nb;   // "other" last
            const uint64_t n = on ? t.typeCount[k] : 0;
            const float h = (plotH - 18 * gUi) * (float)n / (float)mx;
            dl->AddRectFilled(ImVec2(p.x + i * bw + 2, base - h), ImVec2(p.x + (i + 1) * bw - 2, base), ImGui::ColorConvertFloat4ToU32(pal::accent(k == 12 ? 0.35f : 0.8f)));
            const char* lb = dect2::iridiumTypeLabel(k);
            char sh[4] = {lb[0], lb[1], lb[2], 0};   // three letters under a bar, fewer when the bars are narrow
            while (sh[0] && ImGui::CalcTextSize(sh).x > bw - 2) sh[strlen(sh) - 1] = 0;
            const ImVec2 ts = ImGui::CalcTextSize(sh);
            if (sh[0]) dl->AddText(ImVec2(p.x + i * bw + (bw - ts.x) * 0.5f, base + 1 * gUi), IM_COL32(150, 154, 158, 255), sh);
        }
    }
    ImGui::EndGroup();
    ImGui::SameLine(0, gap);
    ImGui::BeginGroup();
    ImGui::BeginChild("##irpan3", ImVec2(colW, H - 4));
    timeBox(a);
    ImGui::Spacing();
    { ImGui::PushTextWrapPos(0); ImGui::TextDisabled("Newest pager message"); ImGui::PopTextWrapPos(); }
    if (on && !t.messages.empty()) {
        const auto& m = t.messages.back();
        ImGui::TextDisabled("to %d%s", m.ric, m.complete ? "" : ", incomplete");
        ImGui::PushFont(a.mono, 0); ImGui::TextWrapped("%s", m.text.c_str()); ImGui::PopFont();
    } else {
        { ImGui::PushTextWrapPos(0); ImGui::TextDisabled(on ? "none yet" : "start the receiver"); ImGui::PopTextWrapPos(); }
    }
    ImGui::EndChild();
    ImGui::EndGroup();
}

// ---------------------------------------------------------------- the hooks

void tab(App& a) {
    loadState();
    kit::modeHeader({19, "Iridium", live(a) ? 1 : a.engine.running() ? 2 : 0, -1000.f, a.freqMhz * 1e6});
    kit::modeNav("iriv", S.view, {{tr("Live"), 0}, {tr("Tracks"), 8}, {tr("Messages"), 1, true}, {tr("Ring alerts"), 2, true}, {tr("Bursts"), 3, true}, {tr("Calls"), 4, true}, {tr("ACARS"), 5, true}, {tr("Log"), 6, true}, {tr("Pager"), 7, true}, {tr("SBD"), 10, true}, {tr("SafetyCast"), 11, true}, {tr("Burst"), 12, true}, {tr("Sky"), 9, true}});
    if (S.view == 8) { kit::sessionItems(19, 3, "iridium"); return; }
    const float W = ImGui::GetContentRegionAvail().x, H = ImGui::GetContentRegionAvail().y;
    if (S.view == 4) { callsView(a); return; }
    if (S.view == 5) { iridiumui::acarsView(a); return; }
    if (S.view == 6) { iridiumui::packetsView(a); return; }
    if (S.view == 7) { iridiumui::pagerView(a); return; }
    if (S.view == 10) { iridiumui::sbdView(a); return; }
    if (S.view == 11) { iridiumui::safetycastView(a); return; }
    if (S.view == 12) { iridiumui::burstView(a); return; }
    if (S.view == 9) { iridiumSkyView(a, W, H); return; }
    if (S.view == 1) { messages(a, W, H); return; }
    if (S.view == 2) { ringAlerts(a); return; }
    if (S.view == 3) {
        scatter(a, ImVec2(W, std::max(160 * gUi, H * 0.62f)));
        ImGui::Spacing();
        ImGui::BeginChild("##iri_bc", ImVec2(0, 0));
        counters(a);
        ImGui::EndChild();
        return;
    }
    const float cw = std::min(340.f * gUi, W * 0.36f);
    ImGui::BeginChild("##iri_l", ImVec2(W - cw - 8 * gUi, H));
    mapView(a, ImGui::GetContentRegionAvail());
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("##iri_r", ImVec2(0, H));
    timeBox(a);
    ImGui::Spacing();
    satDetail(a);
    ImGui::Spacing();
    ImGui::TextDisabled("Frames");
    counters(a);
    ImGui::EndChild();
}

void list(App& a) {
    loadState();
    if (!live(a)) { { ImGui::PushTextWrapPos(0); ImGui::TextDisabled(a.engine.running() ? "starting" : "start the receiver to see satellites"); ImGui::PopTextWrapPos(); } return; }
    if (resultsClearButton("iridium")) a.engine.iridium().clearResults();
    ImGui::TextDisabled("%zu satellites", a.rx.iridium.sats.size());
    satTable(a, true);
}

// The 8-slot table that "empty" data frames carry, and the pager-channel bursts in the unknown format (IRIDIUM-REPORT section 6). Network data only.
void idleTables(App& a) {
    const IridiumTelemetry& t = a.rx.iridium;
    char b[96];
    snprintf(b, sizeof b, "%llu frames, %zu tables", (unsigned long long)t.idleFrames, t.idleTables.size()); kvLine(a, "network table", b, 130);
    snprintf(b, sizeof b, "%llu bursts, unknown format", (unsigned long long)t.pagerData); kvLine(a, "pager-channel data", b, 130);
    if (t.idleTables.empty() || !ImGui::CollapsingHeader("Network table in empty data frames")) return;
    if (ImGui::BeginTable("##iri_idle", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_ScrollY, ImVec2(0, ImGui::GetTextLineHeightWithSpacing() * 9))) {
        ImGui::TableSetupColumn("last"); ImGui::TableSetupColumn("for"); ImGui::TableSetupColumn("frames"); ImGui::TableSetupColumn("channels");
        ImGui::TableSetupColumn("slots (A/B/C)", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();
        for (auto it = t.idleTables.rbegin(); it != t.idleTables.rend(); ++it) {
            const IridiumIdleTableRec& r = *it;
            std::string sl;
            for (const IridiumIdleSlot& x : r.slots) { char c[32]; snprintf(c, sizeof c, "%s%d:%d/%d/%d", sl.empty() ? "" : "  ", x.slot, x.a, x.b, x.c); sl += c; }
            ImGui::TableNextRow();
            ImGui::TableNextColumn(); ImGui::Text("%.0f s", r.last);
            ImGui::TableNextColumn(); ImGui::Text("%.0f s", r.last - r.first);
            ImGui::TableNextColumn(); ImGui::Text("%llu", (unsigned long long)r.frames);
            ImGui::TableNextColumn(); ImGui::Text("%zu", r.channels.size());
            ImGui::TableNextColumn(); ImGui::PushFont(a.mono, 0); ImGui::TextUnformatted(sl.c_str()); ImGui::PopFont();
        }
        ImGui::EndTable();
    }
    helpHint("What is this?", "Empty data frames carry this table instead of zeros. The same table goes out on many channels at once, so it is network information. What A, B and C mean is not known yet.");
}

void receiver(App& a) {
    const IridiumTelemetry& t = a.rx.iridium;
    if (!live(a)) { ImGui::TextDisabled("%s", a.engine.running() ? "starting" : "stopped"); return; }
    char b[128];
    kvLine(a, "state", t.state == 0 ? "searching" : t.state == 1 ? "bursts, no good frame" : "decoding", 130);
    snprintf(b, sizeof b, "%llu good, %llu failed the codes", (unsigned long long)t.blocksOk, (unsigned long long)t.blocksBad); kvLine(a, "frames", b, 130);
    snprintf(b, sizeof b, "%.1f dB Es/N0, offset %+.0f Hz", t.snrDb, t.cfoHz); kvLine(a, "last bursts", b, 130);
    snprintf(b, sizeof b, "%.3f MHz, %.2f Msps", t.centerMhz, t.inputRate / 1e6); kvLine(a, "centre", b, 130);
    snprintf(b, sizeof b, "%llu found, %llu demodulated, %llu repeats", (unsigned long long)t.bursts, (unsigned long long)t.demodulated, (unsigned long long)t.duplicates); kvLine(a, "bursts", b, 130);
    snprintf(b, sizeof b, "%.1f s", t.timeSec); kvLine(a, "signal time", b, 130);
    ImGui::Spacing();
    timeBox(a);
    ImGui::Spacing();
    counters(a);
    ImGui::Spacing();
    idleTables(a);
    ImGui::Spacing();
    satTable(a, false);
}

void status(App& a) {
    const bool run = a.engine.running(), on = live(a);
    const IridiumTelemetry& t = a.rx.iridium;
    const SignalStats& st = a.spec.stats;
    const AdcStatus adc = classifyAdc(st.rmsDbfs, st.peak, st.clipFraction);
    lamp("IQ", run ? (adc == AdcStatus::Overload ? 3 : (adc == AdcStatus::Good ? 1 : 2)) : 0, (int)Ic::Wave); flowNext(12 * gUi);
    lamp("Bursts", !on ? 0 : t.uwPerSec > 0 ? 1 : t.burstsPerSec > 0 ? 2 : 0); flowNext(12 * gUi);
    lamp("Frames", !on ? 0 : t.state == 2 ? 1 : t.blocksOk > 0 ? 2 : 0); flowNext(10 * gUi);
    ImGui::TextDisabled("|"); flowNext(10 * gUi);
    auto ro = [&](const char* label, const std::string& val) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", label); ImGui::SameLine(0, 5 * gUi);
        ImGui::PushFont(a.mono, 0); ImGui::TextUnformatted(val.c_str()); ImGui::PopFont();
        flowNext(15 * gUi);
    };
    char b[64];
    if (!on) { ro("State", run ? "starting" : "stopped"); return; }
    ro("State", t.state == 2 ? "Decoding" : t.state == 1 ? "Bursts" : "Searching");
    snprintf(b, sizeof b, "%.0f/s", t.burstsPerSec); ro("Bursts", b);
    snprintf(b, sizeof b, "%zu", t.sats.size()); ro("Satellites", b);
    snprintf(b, sizeof b, "%llu / %llu", (unsigned long long)t.blocksOk, (unsigned long long)t.blocksBad); ro("Good / bad", b);
    if (t.hasTime) ro("UTC", utcText(t.iridiumUtc, false));
}

void summary(const App& a, std::string& l1, std::string& l2) {
    l1 = "Iridium";
    if (live(a)) l2 = dect2::iridiumSummary(a.rx.iridium);
}

// The engine does not pass the tuned frequency on: the receiver needs it for absolute frequencies and the simplex rule.
void tick(App& a) {
    loadState();
    iridiumSkyTick(a);
    if (!a.engine.running()) { S.pushedCenter = 0; S.pushedThr = -1; return; }
    dect2::IridiumReceiver& r = a.engine.iridium();
    if (live(a)) appcodec::voiceCodecTick("iridium");   // the user's codec plug-in (docs/CODECS.md), loaded whichever tab is shown
    {
        static bool dirMade = false;
        const std::string rec = recordingsDir();
        if (!dirMade) { std::error_code ec; std::filesystem::create_directories(rec, ec); dirMade = true; }
        dect2::IridiumVoice& v = r.voice();
        v.setVolume(a.volume); v.setMuted(a.muted); v.setListenCall(S.listen); v.setRecordFolder(S.record ? rec : std::string());
    }
    if (S.pushedCenter != a.freqMhz) { r.setCenterMhz(a.freqMhz); S.pushedCenter = a.freqMhz; }
    if (S.pushedThr != S.thrDb) { r.setThresholdDb(S.thrDb); S.pushedThr = S.thrDb; }
}

// Save for iridium-toolkit: every burst as a gr-iridium "RAW:" line (.bits). The toolkit's iridium-parser.py turns it into
// output.parsed; anything further (voice included) is done with the toolkit, outside OnAir.
void toolkitSave(App& a) {
    dect2::IridiumReceiver& r = a.engine.iridium();
    const bool on = r.bitsFileOpen();
    ImGui::Spacing();
    ImGui::TextDisabled("SAVE FOR IRIDIUM-TOOLKIT");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Writes every demodulated burst as gr-iridium iridium-extractor RAW lines.\nRun: iridium-parser.py output.bits > output.parsed\nVoice calls are also listed in the Calls view (sound needs your own codec plug-in).");
    ImGui::TextDisabled("format"); ImGui::SameLine(0, 5 * gUi);
    ImGui::SetNextItemWidth(std::min(120 * gUi, ImGui::GetContentRegionAvail().x));
    int fmt = 0;
    static const char* fmts[] = {".bits (RAW)"};
    ImGui::Combo("##irbfmt", &fmt, fmts, 1);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("RAW lines as iridium-extractor writes them. For output.parsed run the toolkit's iridium-parser.py on this file:\nOnAir SDR does not write .parsed itself.");
    ImGui::BeginDisabled(on);
    ImGui::SetNextItemWidth(std::min(160 * gUi, ImGui::GetContentRegionAvail().x));
    if (ImGui::InputText("##irbname", S.bitsName, sizeof S.bitsName)) plat::prefs().setS("iridiumBitsName", S.bitsName);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("File name in the recordings folder, or a full path.");
    ImGui::EndDisabled();
    auto bitsPathFor = [&]() {
        const std::string name = S.bitsName[0] ? S.bitsName : "output.bits";
        const bool full = name.find_first_of("/\\") != std::string::npos;
        return full ? name : recordingsDir() + "/" + name;
    };
    auto startFile = [&]() { S.bitsErr.clear(); if (!r.startBitsFile(bitsPathFor(), &S.bitsErr) && S.bitsErr.empty()) S.bitsErr = "cannot write the file"; };
    auto startNet = [&]() { S.netErr.clear(); if (!r.startBitsStream(S.netTcp, S.netHost, S.netPort, &S.netErr)) S.netOn = false; };
    // settings persist: what was on when the app closed starts again with the receiver
    if (!S.autoTried && a.engine.running()) {
        S.autoTried = true;
        if (S.fileAuto && !r.bitsFileOpen()) startFile();
        if (S.netOn && !r.bitsStreamOpen()) startNet();
    }
    ImGui::BeginDisabled(!a.engine.running() && !on);
    if (ImGui::Button(on ? "Stop##irb" : "Start##irb")) {
        if (on) { r.stopBitsFile(); S.fileAuto = false; }
        else { startFile(); S.fileAuto = S.bitsErr.empty(); }
        plat::prefs().setI("iridiumBitsOn", S.fileAuto ? 1 : 0);
    }
    ImGui::EndDisabled();
    ImGui::SameLine(0, 8 * gUi);
    ImGui::AlignTextToFramePadding();
    ImGui::Text("%llu lines", (unsigned long long)r.bitsLines());
    // the full path is always shown: the file goes to the recordings folder unless a full path was typed
    ImGui::TextDisabled("%s", (on ? r.bitsPath() : bitsPathFor()).c_str());
    if (!S.bitsErr.empty()) ImGui::TextColored(ImVec4(1, 0.4f, 0.4f, 1), "%s", S.bitsErr.c_str());

    ImGui::TextDisabled("LIVE COPY (IP)");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Sends every RAW line as it is demodulated to host:port.\nUDP: one datagram a line. TCP: connects to a listener (e.g. nc -l 4242), reconnects when it drops.");
    const bool netLive = r.bitsStreamOpen();
    ImGui::BeginDisabled(netLive);
    int proto = S.netTcp ? 1 : 0;
    ImGui::SetNextItemWidth(60 * gUi);
    if (ImGui::Combo("##irnproto", &proto, "UDP\0TCP\0")) { S.netTcp = proto == 1; plat::prefs().setI("iridiumNetTcp", proto); }
    ImGui::SameLine(0, 4 * gUi);
    ImGui::SetNextItemWidth(std::min(110 * gUi, ImGui::GetContentRegionAvail().x));
    if (ImGui::InputText("##irnhost", S.netHost, sizeof S.netHost)) plat::prefs().setS("iridiumNetHost", S.netHost);
    ImGui::SameLine(0, 4 * gUi);
    ImGui::SetNextItemWidth(70 * gUi);
    if (ImGui::InputInt("##irnport", &S.netPort, 0, 0)) plat::prefs().setI("iridiumNetPort", S.netPort);
    ImGui::EndDisabled();
    ImGui::BeginDisabled(!a.engine.running() && !netLive);
    if (ImGui::Button(netLive ? "Stop##irn" : "Start##irn")) {
        if (netLive) { r.stopBitsStream(); S.netOn = false; S.netErr.clear(); }
        else { S.netOn = true; startNet(); }
        plat::prefs().setI("iridiumNetOn", S.netOn ? 1 : 0);
    }
    ImGui::EndDisabled();
    ImGui::SameLine(0, 8 * gUi);
    ImGui::AlignTextToFramePadding();
    ImGui::Text("%llu sent", (unsigned long long)r.bitsStreamLines());
    if (!S.netErr.empty()) ImGui::TextColored(ImVec4(1, 0.4f, 0.4f, 1), "%s", S.netErr.c_str());
}

// Unknown bursts: a text line (and optionally a clip of the samples) for every burst OnAir cannot read, for research and bug reports.
void unknownBursts(App& a) {
    dect2::IridiumReceiver& r = a.engine.iridium();
    const bool on = r.unknownLogOpen();
    ImGui::Spacing();
    ImGui::TextDisabled("UNKNOWN BURSTS");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Bursts OnAir SDR finds but cannot read: one text line each (time, frequency, length, level),\nwith the samples of the burst in a .cs8 file next to it if IQ clips is on.\nFor research on bursts OnAir SDR cannot decode yet.");
    ImGui::BeginDisabled(on);
    ImGui::SetNextItemWidth(std::min(160 * gUi, ImGui::GetContentRegionAvail().x));
    if (ImGui::InputText("##irunkname", S.unkName, sizeof S.unkName)) plat::prefs().setS("iridiumUnkName", S.unkName);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("File name in the recordings folder, or a full path.");
    if (ImGui::Checkbox("IQ clips##irunkclips", &S.unkClips)) plat::prefs().setI("iridiumUnkClips", S.unkClips ? 1 : 0);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Also save the samples of each burst (500 kHz, 8 bit) to a .cs8 file with the same name.");
    ImGui::SameLine(0, 8 * gUi);
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("max MB"); ImGui::SameLine(0, 4 * gUi);
    ImGui::SetNextItemWidth(70 * gUi);
    if (ImGui::InputInt("##irunkcap", &S.unkCapMb, 0, 0)) { S.unkCapMb = std::max(1, S.unkCapMb); plat::prefs().setI("iridiumUnkCapMb", S.unkCapMb); }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("The clip file stops growing at this size; the text lines go on.");
    ImGui::EndDisabled();
    auto pathFor = [&]() {
        const std::string name = S.unkName[0] ? S.unkName : "iridium_unknown.txt";
        return name.find_first_of("/\\") != std::string::npos ? name : recordingsDir() + "/" + name;
    };
    auto start = [&]() {
        S.unkErr.clear();
        if (!r.startUnknownLog(pathFor(), S.unkClips, (uint64_t)S.unkCapMb << 20, &S.unkErr) && S.unkErr.empty()) S.unkErr = "cannot write the file";
    };
    // settings persist: what was on when the app closed starts again with the receiver
    if (!S.unkTried && a.engine.running()) {
        S.unkTried = true;
        if (S.unkOn && !r.unknownLogOpen()) start();
    }
    ImGui::BeginDisabled(!a.engine.running() && !on);
    if (ImGui::Button(on ? "Stop##irunk" : "Start##irunk")) {
        if (on) { r.stopUnknownLog(); S.unkOn = false; }
        else { start(); S.unkOn = S.unkErr.empty(); }
        plat::prefs().setI("iridiumUnkOn", S.unkOn ? 1 : 0);
    }
    ImGui::EndDisabled();
    ImGui::SameLine(0, 8 * gUi);
    ImGui::AlignTextToFramePadding();
    ImGui::Text("%llu lines", (unsigned long long)r.unknownLines());
    if (S.unkClips || r.unknownClipBytes()) {
        ImGui::SameLine(0, 8 * gUi);
        ImGui::Text("%.1f MB", (double)r.unknownClipBytes() / (1024.0 * 1024.0));
    }
    if (r.unknownClipsFull()) { ImGui::SameLine(0, 8 * gUi); ImGui::TextColored(pal::warnAmber(), "clips full"); }
    ImGui::TextDisabled("%s", (on ? r.unknownPath() : pathFor()).c_str());
    if (!S.unkErr.empty()) ImGui::TextColored(pal::badRed(), "%s", S.unkErr.c_str());
}

void decoder(App& a, bool&) {
    loadState();
    ImGui::TextDisabled("THRESHOLD"); ImGui::SameLine(0, 5 * gUi);
    ImGui::SetNextItemWidth(std::min(90 * gUi, ImGui::GetContentRegionAvail().x));   // no wider than the side panel
    if (ImGui::SliderFloat("##irthr", &S.thrDb, 8.f, 24.f, "%.0f dB")) plat::prefs().setD("iridiumThr", S.thrDb);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Burst level over the noise floor needed to demodulate a burst. Lower finds weaker bursts but costs more CPU on noise.");
    toolkitSave(a);
    unknownBursts(a);
}

void synth(App& a, bool& changed) {
    SynthConfig& sc = a.tune.synth;
    ImGui::TextDisabled("satellites");
    flowNext(); ImGui::SetNextItemWidth(90 * gUi);
    static const char* nsat[] = {"1", "2", "3", "4"};
    int n = (sc.modeOpt[0] > 0 ? std::min(4, sc.modeOpt[0]) : 3) - 1;
    if (ImGui::Combo("##irn", &n, nsat, 4)) { sc.modeOpt[0] = n + 1; changed = true; }
    flowNext(); ImGui::TextDisabled("seed"); ImGui::SameLine(); ImGui::SetNextItemWidth(70 * gUi);
    int seed = sc.modeOpt[1];
    if (ImGui::InputInt("##irseed", &seed, 0)) { sc.modeOpt[1] = std::max(0, seed); changed = true; }
    flowNext();
    bool quiet = sc.modeOpt[2] != 0;
    if (ImGui::Checkbox("no traffic", &quiet)) { sc.modeOpt[2] = quiet ? 1 : 0; changed = true; }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Leave out the voice-like traffic bursts.");
    flowNext(); ImGui::TextDisabled("C/N0"); ImGui::SameLine(); ImGui::SetNextItemWidth(90 * gUi);
    float cn0 = sc.modeVal[0] > 0 ? (float)sc.modeVal[0] : 0.f;
    if (ImGui::SliderFloat("##ircn0", &cn0, 0.f, 80.f, cn0 > 0 ? "%.0f dB-Hz" : "from SNR")) { sc.modeVal[0] = cn0; changed = true; }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Carrier to noise density of a satellite at the zenith; 0 uses the SNR setting (C/N0 = Es/N0 + 44 dB).");
}

void meters(const App& a, std::vector<ModeMeter>& out) {
    const IridiumTelemetry& t = a.rx.iridium;
    out.push_back({"BURSTS /s", "%.0f", t.burstsPerSec, 0, 400, t.uwPerSec > 0 ? 1 : 0});
    out.push_back({"Es/N0  dB", "%.0f", t.snrDb, 0, 30, t.snrDb >= 15 ? 1 : t.snrDb >= 10 ? 2 : 3});
    out.push_back({"SATELLITES", "%.0f", (double)t.sats.size(), 0, 6, t.sats.empty() ? 0 : 1});
    const double tot = (double)(t.blocksOk + t.blocksBad);
    const double good = tot > 0 ? 100.0 * (double)t.blocksOk / tot : 0.0;
    out.push_back({"FRAMES OK  %", "%.0f", good, 0, 100, tot == 0 ? 0 : good >= 90 ? 1 : good >= 60 ? 2 : 3});
}

} // namespace

// Simple view: the map, the messages, the calls and the time / satellite readouts side by side
static void command(App& a) {
    loadState();
    kit::modeHeader({19, "Iridium", live(a) ? 1 : a.engine.running() ? 2 : 0, -1000.f, a.freqMhz * 1e6});
    modepanel::panes({{"##iricmap", tr("Map"), [&a] { mapView(a, ImGui::GetContentRegionAvail()); }, 1.f, 260.f},
                      {"##iricmsg", tr("Messages"), [&a] { const ImVec2 v = ImGui::GetContentRegionAvail(); messages(a, v.x, v.y); }, 2.2f, 300.f},
                      {"##iriccall", tr("Calls"), [&a] { callsView(a); }, 1.f, 220.f},
                      {"##iricsat", tr("Satellites"), [&a] { timeBox(a); ImGui::Spacing(); satDetail(a); ImGui::Spacing(); counters(a); }, 0.9f, 220.f}}, 280.f);
}

extern const ModeUi kIridiumUi;
const ModeUi kIridiumUi = {
    .sideTitle = "SATELLITES",
    .tabName = "Iridium",
    .tabIcon = Ic::Globe,
    .tab = tab,
    .receiver = receiver,
    .list = list,
    .panels = panels,
    .status = status,
    .summary = summary,
    .decoder = decoder,
    .synth = synth,
    .tick = tick,
    .meters = meters,
    .command = command,
};
