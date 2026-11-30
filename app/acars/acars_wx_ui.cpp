// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Airport weather cards (acars_wx_ui.h): one card per airport with its D-ATIS replies (arrival, departure or combined, 4.9) and the newest METAR / SPECI and TAF, fed by ACARS, VDL2 and HFDL.
#include "acars_wx_ui.h"
#include "app.h"
#include "dect2/acars/acars_datis.h"
#include "dect2/acars/acars_metar.h"
#include <cstdio>
#include <map>

namespace {
dect2::WxBook gBook;
dect2::DatisBook gAtis;
uint64_t gLast[3] = {0, 0, 0};
const char* const kSrc[3] = {"ACARS", "VDL2", "HFDL"};

struct Card {
    const dect2::DatisBook::Row* arr = nullptr;
    const dect2::DatisBook::Row* dep = nullptr;
    const dect2::DatisBook::Row* comb = nullptr;
    const dect2::WxBook::Row* metar = nullptr;
    const dect2::WxBook::Row* taf = nullptr;
};

template <class... A> std::string fmt(const char* f, A... a) { char b[128]; snprintf(b, sizeof b, f, a...); return b; }

// the METAR or SPECI in one monospace line: category, wind, visibility, cloud, temperature / dew point, QNH
std::string metarLine(const dect2::WxReport& r) {
    const std::string wind = !r.hasWind ? "-" : r.variable ? fmt("VRB%dkt", r.windKt) : r.gustKt ? fmt("%03d/%dG%dkt", r.windDir, r.windKt, r.gustKt) : fmt("%03d/%dkt", r.windDir, r.windKt);
    const std::string vis = r.cavok ? "CAVOK" : r.hasVis ? fmt("%.0fm", r.visM) : "-";
    const std::string temp = r.hasTemp ? fmt("%d/%d", r.tempC, r.dewC) : "-";
    const std::string qnh = r.hasQnh ? fmt("Q%.0f", r.qnhHpa) : "-";
    return fmt("%s %s %s %s %s %s", r.category.empty() ? "-" : r.category.c_str(), wind.c_str(), vis.c_str(), r.clouds.empty() ? "-" : r.clouds.c_str(), temp.c_str(), qnh.c_str());
}

// one D-ATIS reply: "Arrival ATIS  C  1453Z", then the body in monospace
void atisBlock(const App& app, const char* what, const dect2::DatisReport& r, const std::string& source) {
    ImGui::PushFont(app.mono, 0);
    if (r.hhmm >= 0) ImGui::Text("%s  %c  %04dZ", what, r.letter, r.hhmm); else ImGui::Text("%s  %c", what, r.letter);
    ImGui::PushTextWrapPos(0);
    ImGui::TextUnformatted(r.text.c_str());
    ImGui::PopTextWrapPos();
    ImGui::PopFont();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", source.c_str());
}
}

void acarsWxFeed(int source, uint64_t serial, const std::string& text, int64_t wallTime) {
    if (source < 0 || source > 2 || serial <= gLast[source] || text.empty()) return;
    gLast[source] = serial;
    gBook.addText(text, wallTime, kSrc[source]);
    gAtis.addText(text, wallTime, kSrc[source]);
}

void acarsWxView(const App& app) {
    { ImGui::PushTextWrapPos(0);
      ImGui::TextDisabled("%s", tr("Airport weather (METAR, SPECI, TAF) found in the text of ACARS, VDL2 and HFDL messages: weather requests, D-ATIS and printer uplinks. Flight category from ceiling and visibility (FAA: LIFR, IFR, MVFR, VFR)."));
      ImGui::PopTextWrapPos(); }
    if (gBook.rows().empty() && gAtis.rows().empty()) { ImGui::TextDisabled("%s", tr("no weather report in the messages yet")); return; }

    std::map<std::string, Card> cards;
    for (const auto& [key, row] : gAtis.rows()) {
        Card& c = cards[row.rep.airport];
        if (row.rep.type == "ARR") c.arr = &row; else if (row.rep.type == "DEP") c.dep = &row; else c.comb = &row;
    }
    for (const auto& [key, row] : gBook.rows()) {
        Card& c = cards[row.rep.station];
        if (row.rep.kind == "TAF") c.taf = &row; else c.metar = &row;
    }

    ImGui::BeginChild("##acwxcards", ImVec2(0, ImGui::GetContentRegionAvail().y), false);
    for (const auto& [icao, c] : cards) {
        ImGui::PushID(icao.c_str());
        ImGui::TextUnformatted(icao.c_str());
        if (c.arr) atisBlock(app, tr("Arrival ATIS"), c.arr->rep, c.arr->source);
        if (c.dep) atisBlock(app, tr("Departure ATIS"), c.dep->rep, c.dep->source);
        if (c.comb) atisBlock(app, tr("ATIS"), c.comb->rep, c.comb->source);
        if (c.metar) {
            ImGui::PushFont(app.mono, 0);
            ImGui::PushTextWrapPos(0);
            ImGui::Text("METAR %s", metarLine(c.metar->rep).c_str());
            ImGui::PopTextWrapPos();
            ImGui::PopFont();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s\n%s, heard %d times", c.metar->rep.raw.c_str(), c.metar->source.c_str(), c.metar->count);
        }
        if (c.taf) {
            ImGui::PushFont(app.mono, 0);
            ImGui::PushTextWrapPos(0);
            ImGui::Text("TAF %s", c.taf->rep.raw.c_str());
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s, heard %d times", c.taf->source.c_str(), c.taf->count);
            ImGui::PopTextWrapPos();
            ImGui::PopFont();
        }
        ImGui::Separator();
        ImGui::PopID();
    }
    ImGui::EndChild();
}
