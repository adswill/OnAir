// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// HF digital, the FT8 / FT4 / FT2 / WSPR view of the main tab (called by hfdig_ui.cpp): which modes decode, the slot clock and its
// error, and the decodes: a list per slot (UTC, dB, DT, Hz, mode, message; CQ calls highlighted), the stations on the map (the ADS-B
// map, by their locators) and the WSPR spots.
#include "dect2/common/time_fmt.h"
#include "app.h"
#include "../d40/d40_ui.h"
#include "ham/ham_events_ui.h"
#include "../adsb/adsb_map.h"
#include "ui/kit/kit.h"
#include "ui/kit/export.h"
#include "ui/msglog_ui.h"
#include "dect2/hfdig/hfdig_ftx.h"
#include "dect2/hfdig/hfdig_rx.h"
#include "dect2/hfdig/hfdig_tel.h"
#include "dect2/hfdig/hfdig_balloon.h"
#include "dect2/ham/ham_flag.h"
#include "dect2/ham/ham_wsjtx_udp.h"
#include <ctime>
#include <set>
#include "ham/ham_ops_ui.h"
#include "dect2/map/contact_graph.h"
#include "../map/contact_lines.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <string>
#include <unordered_map>
#include <vector>

// hfdig_multiband_ui.cpp: the "Monitor bands" panel and the band filter of the combined list
void hfdigMultiBandPanel(App& a, const dect2::HfdigTelemetry& t);
bool hfdigMultiBandActive();
bool hfdigMbShown(const dect2::FtxDecode& d);
int hfdigMbBandOf(const dect2::FtxDecode& d);

namespace {

struct State {
    int view = 0;        // 0 decodes, 1 map, 2 WSPR spots
    int filter = 0;      // 0 all, 1 + mode
    bool cqOnly = false;
    adsbmap::View map;
    bool mapFollow = true;
    bool loaded = false;
};
State S;

void utcText(double t, char* out, size_t n, bool seconds = true) {
    snprintf(out, n, "%s", dect2::timefmt::format((int64_t)std::floor(t), dect2::timefmt::zone(), seconds ? dect2::timefmt::Style::Clock : dect2::timefmt::Style::ClockShort, false).c_str());
}

ImVec4 modeColour(int m) {
    switch (m) {
    case 0: return ImVec4(0.55f, 0.78f, 0.95f, 1);
    case 1: return ImVec4(0.62f, 0.85f, 0.58f, 1);
    case 2: return ImVec4(0.85f, 0.70f, 0.95f, 1);
    case 4: return ImVec4(0.95f, 0.60f, 0.55f, 1);   // JT65
    case 5: return ImVec4(0.55f, 0.90f, 0.85f, 1);   // JT9
    case 10: return ImVec4(0.90f, 0.82f, 0.58f, 1);   // JT4
    case 6: return ImVec4(0.98f, 0.85f, 0.50f, 1);   // Q65
    case 7: case 9: return ImVec4(0.70f, 0.75f, 0.98f, 1);   // FST4, FST4W
    case 8: return ImVec4(0.90f, 0.65f, 0.80f, 1);   // MSK144
    default: return ImVec4(0.95f, 0.75f, 0.45f, 1);
    }
}

bool shown(const dect2::FtxDecode& d) {
    if (S.filter > 0 && d.mode != S.filter - 1 && !(S.filter == 8 && d.mode == 9)) return false;   // FST4 also shows its FST4W decodes
    if (S.cqOnly && !d.cq) return false;
    if (!hfdigMbShown(d)) return false;
    return true;
}

// the country of a call as a small chip with its ISO code (the font has no flag emoji): colour from the code so a country keeps its colour; the tooltip names it (#708)
void countryChip(const std::string& call) {
    static std::unordered_map<std::string, std::string> cache;
    static size_t tableSize = 0;
    const size_t sz = hamOps().dxcc.prefixCount();
    if (sz != tableSize || cache.size() > 4000) { cache.clear(); tableSize = sz; }
    auto it = cache.find(call);
    if (it == cache.end()) it = cache.emplace(call, dect2::ham::callIso(call, hamOps().dxcc)).first;
    const std::string& iso = it->second;
    if (iso.empty()) return;
    const unsigned h = ((unsigned)iso[0] * 31u + (unsigned)iso[1]) * 2654435761u;
    const ImVec4 bg = ImColor::HSV(((h >> 8) & 0xFF) / 255.0f, 0.45f, 0.55f).Value;
    const ImVec2 ts = ImGui::CalcTextSize(iso.c_str()), p0 = ImGui::GetCursorScreenPos();
    const float padX = 3 * gUi;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p0, ImVec2(p0.x + ts.x + 2 * padX, p0.y + ts.y), ImGui::GetColorU32(bg), 3 * gUi);
    dl->AddText(ImVec2(p0.x + padX, p0.y), kit::u32(kit::tokens().text), iso.c_str());
    ImGui::Dummy(ImVec2(ts.x + 2 * padX, ts.y));
    if (ImGui::IsItemHovered()) { const std::string t = hamCountryTag(call); if (!t.empty()) ImGui::SetTooltip("%s", t.c_str()); }
}

// WSJT-X UDP (GridTracker, JTAlert, Log4OM listen on port 2237): Heartbeat every 15 s, a Status on a new slot and a Decode for every FT8 / FT4
// decode that is not early. Opt-in, default off; the first pass after switching on only marks what is already listed as sent (#708).
struct Udp {
    bool loaded = false, on = false;
    std::string host = "127.0.0.1";
    int port = dect2::ham::wsjtx::kDefaultPort;
    dect2::ham::wsjtx::Sender tx;
    std::set<std::string> sent;
    double lastHb = 0, lastStatusSlot = 0;
    bool primed = false;
    uint64_t packets = 0;
};
Udp U;

void udpLoad() {
    if (U.loaded) return;
    U.loaded = true;
    plat::Prefs& p = plat::basePrefs();
    U.on = p.getB("ftx.udpOn", false); U.host = p.getS("ftx.udpHost", "127.0.0.1"); U.port = (int)p.getI("ftx.udpPort", dect2::ham::wsjtx::kDefaultPort);
}

void udpPump(const dect2::HfdigFtxTelemetry& f) {
    namespace w = dect2::ham::wsjtx;
    udpLoad();
    if (!U.on) { U.primed = false; return; }
    if (!U.tx.configure(U.host, U.port)) return;
    const double now = (double)std::time(nullptr);
    if (now - U.lastHb >= 15) { U.lastHb = now; if (U.tx.send(w::encodeHeartbeat("OnAir", "4.7", ""))) U.packets++; }
    std::vector<std::vector<uint8_t>> out;
    for (const dect2::FtxDecode& d : f.decodes) {
        const std::string mc = w::modeChar(dect2::ftxModeName(d.mode));
        if (mc.empty() || d.early) continue;
        const std::string key = std::to_string((long long)d.slotUtc) + "|" + mc + "|" + std::to_string((int)d.hz) + "|" + d.msg;
        if (!U.sent.insert(key).second) continue;
        if (!U.primed) continue;   // what was listed before the switch-on is not sent
        if (d.dialHz > 0 && d.slotUtc != U.lastStatusSlot) {
            U.lastStatusSlot = d.slotUtc;
            w::StatusMsg st; st.dialHz = (uint64_t)d.dialHz; st.mode = d.mode == 1 ? "FT4" : "FT8"; st.trPeriod = d.mode == 1 ? 8 : 15; st.rxDf = (uint32_t)d.hz;
            st.deCall = plat::basePrefs().getS("ham.call", ""); st.deGrid = plat::basePrefs().getS("ham.grid", "");
            out.push_back(w::encodeStatus("OnAir", st));
        }
        w::DecodeMsg m; m.msSinceMidnight = (uint32_t)(std::fmod(d.slotUtc, 86400.0) * 1000.0); m.snr = (int)std::lround(d.snrDb); m.dt = d.dt;
        m.df = (uint32_t)std::max(0.0f, d.hz); m.mode = mc; m.text = d.msg;
        out.push_back(w::encodeDecode("OnAir", m));
    }
    U.primed = true;
    if (U.sent.size() > 6000) U.sent.clear();
    for (const auto& pkt : out) if (U.tx.send(pkt)) U.packets++;
}

void udpSettingsUi() {
    udpLoad();
    plat::Prefs& p = plat::basePrefs();
    if (ImGui::Checkbox("Send decodes to GridTracker / WSJT-X UDP", &U.on)) { p.setB("ftx.udpOn", U.on); p.flush(); }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Sends the FT8 and FT4 decodes as WSJT-X network messages (Heartbeat, Status, Decode) to the address and port below, so GridTracker, JTAlert or Log4OM can show them. In GridTracker, set its WSJT-X / UDP port to the same number (2237 by default). Off by default.");
    if (!U.on) return;
    ImGui::SameLine(0, 8 * gUi);
    static char host[96]; static bool init = false;
    if (!init) { init = true; snprintf(host, sizeof host, "%s", U.host.c_str()); }
    ImGui::SetNextItemWidth(110 * gUi);
    if (ImGui::InputText("##ftxudph", host, sizeof host)) { U.host = host; p.setS("ftx.udpHost", U.host); p.flush(); }
    ImGui::SameLine(0, 4 * gUi);
    ImGui::SetNextItemWidth(60 * gUi);
    if (ImGui::InputInt("##ftxudpp", &U.port, 0, 0)) { U.port = std::clamp(U.port, 1, 65535); p.setI("ftx.udpPort", U.port); p.flush(); }
    ImGui::SameLine(0, 4 * gUi);
    ImGui::TextDisabled("%llu sent%s%s", (unsigned long long)U.packets, U.tx.error().empty() ? "" : ", ", U.tx.error().c_str());
}

void decodeTable(App& a, const dect2::HfdigFtxTelemetry& f, bool wsprOnly) {
    if (!wsprOnly)   // who hears me and the antenna pattern (View > Insights); the hub keeps only what is new
        for (const dect2::FtxDecode& d : f.decodes) if (d.mode != 3) insightFeedFtx(d.slotUtc, d.dialHz, d.msg, d.snrDb);
    {   // the decodes as a file: Save results (CSV / JSON ...), Copy CSV, and the text log with Auto-save (a new file each day) (#432)
        static std::string note;
        resexp::Table x; x.cols = {"time_utc_s", "mode", "snr_db", "dt_s", "audio_hz", "dial_hz", "call", "grid", "dbm", "message"};
        std::vector<dect2::msglog::Row> rows;
        for (const dect2::FtxDecode& d : f.decodes) {   // oldest first
            if (wsprOnly ? d.mode != 3 : !shown(d)) continue;
            x.add({resexp::num(d.slotUtc, 0), dect2::ftxModeName(d.mode), resexp::num(d.snrDb, 0), resexp::num(d.dt, 1), resexp::num(d.hz, d.mode == 3 ? 1 : 0),
                   d.dialHz > 0 ? resexp::num(d.dialHz, 0) : "", d.call, d.grid, d.dbm >= 0 ? std::to_string(d.dbm) : "", d.msg}, d.slotUtc);
            dect2::msglog::Row r; r.epoch = (int64_t)d.slotUtc; r.mode = dect2::ftxModeName(d.mode); r.freqHz = d.dialHz; r.address = d.call; r.text = d.msg;
            rows.push_back(std::move(r));
        }
        kit::exportBar(x, wsprOnly ? "wspr" : "ftx", note, wsprOnly ? "ftxxw" : "ftxxd");
        ImGui::SameLine();
        msglog_ui::bar(wsprOnly ? "wspr" : "ftx", wsprOnly ? "WSPR" : "FT8", rows);
    }
    const ImGuiTableFlags fl = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_BordersInnerV;
    const bool mb = hfdigMultiBandActive();   // the monitor is on: the dial frequency of every decode is shown
    const int cols = (wsprOnly ? 9 : 7) + (mb ? 2 : 0);
    if (!ImGui::BeginTable(wsprOnly ? "##ftx_w" : "##ftx_d", cols, fl, ImVec2(0, ImGui::GetContentRegionAvail().y))) return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("UTC");
    ImGui::TableSetupColumn("dB");
    ImGui::TableSetupColumn("DT");
    ImGui::TableSetupColumn("Hz");
    if (mb) { ImGui::TableSetupColumn("Band"); ImGui::TableSetupColumn("Dial MHz"); }
    if (wsprOnly) {
        ImGui::TableSetupColumn("Call");
        ImGui::TableSetupColumn("Grid");
        ImGui::TableSetupColumn("dBm");
        ImGui::TableSetupColumn("Ctry");
        ImGui::TableSetupColumn("Message", ImGuiTableColumnFlags_WidthStretch);
    } else {
        ImGui::TableSetupColumn("Mode");
        ImGui::TableSetupColumn("Ctry");
        ImGui::TableSetupColumn("Message", ImGuiTableColumnFlags_WidthStretch);
    }
    ImGui::TableHeadersRow();
    double lastSlot = -1;
    int lastMode = -1;
    for (size_t i = f.decodes.size(); i-- > 0;) {   // newest slot first
        const dect2::FtxDecode& d = f.decodes[i];
        if (wsprOnly ? d.mode != 3 : !shown(d)) continue;
        const bool newSlot = d.slotUtc != lastSlot || d.mode != lastMode;
        lastSlot = d.slotUtc; lastMode = d.mode;
        ImGui::TableNextRow();
        if (newSlot) ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg1, IM_COL32(40, 46, 50, 255));
        char b[32];
        ImGui::PushFont(a.mono, 0);
        ImGui::TableNextColumn();
        utcText(d.slotUtc, b, sizeof b, d.mode != 3);
        if (newSlot) ImGui::TextUnformatted(b); else ImGui::TextDisabled("%s", b);
        ImGui::TableNextColumn(); ImGui::Text("%+3.0f", d.snrDb);
        ImGui::TableNextColumn(); ImGui::Text("%+4.1f", d.dt);
        ImGui::TableNextColumn(); ImGui::Text(d.mode == 3 ? "%7.1f" : "%5.0f", d.hz);
        if (mb) {
            const int bd = hfdigMbBandOf(d);
            ImGui::TableNextColumn(); if (bd >= 0) ImGui::TextUnformatted(dect2::mbBand(bd).name);
            ImGui::TableNextColumn(); if (d.dialHz > 0) ImGui::Text("%.4f", d.dialHz / 1e6);
        }
        if (wsprOnly) {
            ImGui::TableNextColumn(); ImGui::TextUnformatted(d.call.c_str());
            ImGui::TableNextColumn(); ImGui::TextUnformatted(d.grid.c_str());
            ImGui::TableNextColumn(); if (d.dbm >= 0) ImGui::Text("%d", d.dbm);
        } else {
            ImGui::TableNextColumn(); ImGui::TextColored(modeColour(d.mode), "%s", dect2::ftxModeName(d.mode));
        }
        ImGui::TableNextColumn(); countryChip(d.call);
        ImGui::TableNextColumn();
        if (d.cq && d.mode != 3) ImGui::TextColored(pal::okGreen(), "%s", d.msg.c_str());
        else ImGui::TextUnformatted(d.msg.c_str());
        if (wsprOnly) { const dect2::WsprBalloon bl = dect2::wsprBalloonDecode(d.call, d.grid, d.dbm); if (bl.ok) { ImGui::SameLine(); ImGui::TextDisabled("%s", dect2::wsprBalloonText(bl).c_str()); } }
        if (!wsprOnly && d.mode != 3 && !d.call.empty()) {   // a call heard once that is one character from a call heard often (View > Insights > Ham)
            std::string why;
            const std::string likely = insightBustedHint(d.call, &why);
            if (!likely.empty()) {
                ImGui::SameLine(); ImGui::TextColored(pal::warnAmber(), "(%s?)", likely.c_str());
                if (ImGui::IsItemHovered()) ImGui::SetTooltip(tr("%s may be a busted copy: %s"), d.call.c_str(), why.c_str());
            }
        }
        if (d.mirrored) { ImGui::SameLine(); ImGui::TextDisabled("(upside down)"); }
        if (d.early) { ImGui::SameLine(); ImGui::TextDisabled("(early)"); if (ImGui::IsItemHovered()) ImGui::SetTooltip("Decoded before the slot ended; the full decode replaces it."); }
        if (d.how == 1) { ImGui::SameLine(); ImGui::TextDisabled("(combined)"); if (ImGui::IsItemHovered()) ImGui::SetTooltip("Decoded by adding this signal's soft bits from earlier slots (the same message repeated)."); }
        else if (d.how == 2) { ImGui::SameLine(); ImGui::TextDisabled("(a-priori)"); if (ImGui::IsItemHovered()) ImGui::SetTooltip("Decoded with the calls of a conversation heard on the band taken as known."); }
        ImGui::PopFont();
    }
    ImGui::EndTable();
}

void mapView(App& a, const dect2::HfdigFtxTelemetry& f, ImVec2 size) {
    // the newest decode of each call with a locator
    struct Pt { std::string call, grid; double lat, lon; int mode; bool cq; float snr; };
    std::vector<Pt> pts;
    for (size_t i = f.decodes.size(); i-- > 0;) {
        const auto& d = f.decodes[i];
        if (d.call.empty() || d.grid.empty() || !shown(d)) continue;
        bool have = false;
        for (const auto& p : pts) have |= p.call == d.call;
        if (have) continue;
        double la, lo;
        if (!dect2::ftxGridToLatLon(d.grid, la, lo)) continue;
        pts.push_back({d.call, d.grid, la, lo, d.mode, d.cq, d.snrDb});
    }
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    if (S.mapFollow && !pts.empty()) {
        double la0 = 90, la1 = -90, lo0 = 180, lo1 = -180;
        for (const auto& p : pts) { la0 = std::min(la0, p.lat); la1 = std::max(la1, p.lat); lo0 = std::min(lo0, p.lon); lo1 = std::max(lo1, p.lon); }
        S.map.lat = (la0 + la1) / 2; S.map.lon = (lo0 + lo1) / 2;
        const double span = std::max(2.0, std::max(lo1 - lo0, (la1 - la0) * 1.4));
        S.map.zoom = std::max(adsbmap::kMinZoom, std::min(8, (int)std::floor(std::log2(0.7 * size.x * 360.0 / (256.0 * span)))));
    }
    const double lat0 = S.map.lat, lon0 = S.map.lon; const int zoom0 = S.map.zoom;
    adsbmap::draw(S.map, size);
    if (S.map.lat != lat0 || S.map.lon != lon0 || S.map.zoom != zoom0) S.mapFollow = false;   // panned or zoomed (the wheel at the centre moves nothing)
    const auto& co = contactlines::options();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(p0, ImVec2(p0.x + size.x, p0.y + size.y), true);
    size_t nLines = 0;
    if (co.lines) {
        // the contacts of the messages shown, up to the newest one
        dect2::ContactGraph g(co.keepMin * 60.0);
        double now = 0;
        for (const auto& d : f.decodes) if (shown(d)) now = std::max(now, d.slotUtc);
        for (const auto& d : f.decodes) if (shown(d) && d.slotUtc >= now - co.keepMin * 60.0) g.add(d.slotUtc, d.msg, d.mode, d.dialHz, d.grid);
        g.expire(now);
        ImVec2 click;
        if (adsbmap::clickedAt(click)) contactlines::pickAt(g, click);
        nLines = contactlines::draw(dl, g, now, S.map.lon);
    }
    for (const auto& p : pts) {
        const ImVec2 q = adsbmap::project(p.lat, p.lon);
        if (q.x < p0.x - 60 || q.y < p0.y - 30 || q.x > p0.x + size.x + 60 || q.y > p0.y + size.y + 30) continue;
        const ImVec4 c = modeColour(p.mode);
        const ImU32 col = ImGui::ColorConvertFloat4ToU32(c);
        dl->AddCircleFilled(q, 4.5f * gUi, col);
        contactlines::markSelected(dl, p.call, q);
        dl->AddCircle(q, 4.5f * gUi, p.cq ? IM_COL32(120, 230, 140, 255) : IM_COL32(0, 0, 0, 150), 16, p.cq ? 1.8f : 1.f);
        if (adsbmap::labelsAt(S.map.zoom, false)) {
        const ImVec2 ts = ImGui::CalcTextSize(p.call.c_str());
        const ImVec2 lp(q.x + 8 * gUi, q.y - ts.y * 0.5f - 2 * gUi);
        dl->AddRectFilled(lp, ImVec2(lp.x + ts.x + 8 * gUi, lp.y + ts.y + 4 * gUi), IM_COL32(10, 12, 14, 210), 2.f);
        dl->AddText(ImVec2(lp.x + 4 * gUi, lp.y + 2 * gUi), IM_COL32(235, 238, 240, 255), p.call.c_str());
        }
    }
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
    contactlines::controls();
    ImGui::SameLine(0, 6 * gUi);
    adsbmap::tileControls("never the locators themselves");
    plat::prefs().setI("ftxZoom", S.map.zoom);
    ImGui::SetCursorScreenPos(ImVec2(p0.x + 8 * gUi, p0.y + size.y - ImGui::GetTextLineHeight() - 6 * gUi));
    if (pts.empty()) adsbmap::legend(size.x, "no locators heard yet");
    else if (co.lines) adsbmap::legend(size.x, tr("%zu stations by their locators, %zu contact lines"), pts.size(), nLines);
    else adsbmap::legend(size.x, "%zu stations by their locators (the middle of the square)", pts.size());
    ImGui::SetCursorScreenPos(ImVec2(p0.x, p0.y + size.y));
    ImGui::Dummy(ImVec2(0, 0));   // an item after SetCursorScreenPos: ImGui otherwise reports "extend window/parent boundaries"
}

} // namespace

// the usual dial frequencies (upper sideband) of each mode, as WSJT-X lists them; 60 m WSPR is the Region 1 one
struct FtxBand { const char* name; double mhz; };
const FtxBand kFt8Bands[] = {{"160m", 1.840}, {"80m", 3.573}, {"60m", 5.357}, {"40m", 7.074}, {"30m", 10.136}, {"20m", 14.074}, {"17m", 18.100},
                             {"15m", 21.074}, {"12m", 24.915}, {"11m", 27.265}, {"10m", 28.074}, {"6m", 50.313}, {"4m", 70.154}, {"2m", 144.174}};
const FtxBand kFt4Bands[] = {{"80m", 3.575}, {"40m", 7.0475}, {"30m", 10.140}, {"20m", 14.080}, {"17m", 18.104}, {"15m", 21.140},
                             {"12m", 24.919}, {"10m", 28.180}, {"6m", 50.318}, {"2m", 144.170}};
const FtxBand kFt2Bands[] = {{"20m", 14.084}};
// JT65 / JT9 / Q65 / FST4 / MSK144: the dial frequencies WSJT-X lists (JT65 and JT9 on the same bands, 2 kHz apart; MSK144 and Q65 on the VHF meteor-scatter / EME frequencies)
const FtxBand kJt65Bands[] = {{"160m", 1.838}, {"80m", 3.570}, {"40m", 7.076}, {"30m", 10.138}, {"20m", 14.076}, {"17m", 18.102}, {"15m", 21.076},
                              {"12m", 24.917}, {"10m", 28.076}, {"6m", 50.310}, {"2m", 144.120}};
const FtxBand kJt9Bands[] = {{"160m", 1.839}, {"80m", 3.572}, {"40m", 7.078}, {"30m", 10.140}, {"20m", 14.078}, {"17m", 18.104}, {"15m", 21.078},
                             {"12m", 24.919}, {"10m", 28.078}};
const FtxBand kQ65Bands[] = {{"20m", 14.100}, {"10m", 28.100}, {"6m", 50.275}, {"2m", 144.116}, {"70cm", 432.065}};
const FtxBand kFst4Bands[] = {{"160m", 1.8366}, {"80m", 3.5686}, {"40m", 7.0386}, {"30m", 10.1387}, {"20m", 14.0956}, {"17m", 18.1046}, {"15m", 21.0946},
                              {"10m", 28.1246}};
const FtxBand kJt4Bands[] = {{"2m", 144.120}, {"70cm", 432.065}, {"23cm", 1296.100}};   // EME / weak-signal calling areas
const FtxBand kMsk144Bands[] = {{"10m", 28.145}, {"6m", 50.260}, {"4m", 70.230}, {"2m", 144.150}};
const FtxBand kWsprBands[] = {{"160m", 1.8366}, {"80m", 3.5686}, {"60m", 5.3647}, {"40m", 7.0386}, {"30m", 10.1387}, {"20m", 14.0956},
                              {"17m", 18.1046}, {"15m", 21.0946}, {"12m", 24.9246}, {"10m", 28.1246}, {"6m", 50.293}, {"2m", 144.489}};

void bandButtons(App& a, int mode) {
    const FtxBand* b = kFt8Bands; int n = IM_ARRAYSIZE(kFt8Bands);
    if (mode == 1) { b = kFt4Bands; n = IM_ARRAYSIZE(kFt4Bands); }
    else if (mode == 2) { b = kFt2Bands; n = IM_ARRAYSIZE(kFt2Bands); }
    else if (mode == 3) { b = kWsprBands; n = IM_ARRAYSIZE(kWsprBands); }
    else if (mode == 4) { b = kJt65Bands; n = IM_ARRAYSIZE(kJt65Bands); }
    else if (mode == 5) { b = kJt9Bands; n = IM_ARRAYSIZE(kJt9Bands); }
    else if (mode == 6) { b = kQ65Bands; n = IM_ARRAYSIZE(kQ65Bands); }
    else if (mode == 7 || mode == 9) { b = kFst4Bands; n = IM_ARRAYSIZE(kFst4Bands); }
    else if (mode == 10) { b = kJt4Bands; n = IM_ARRAYSIZE(kJt4Bands); }
    else if (mode == 8) { b = kMsk144Bands; n = IM_ARRAYSIZE(kMsk144Bands); }
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("Band"); flowNext(6 * gUi);
    for (int i = 0; i < n; i++) {
        const bool here = std::fabs(a.freqMhz - b[i].mhz) < 0.002;
        if (here) ImGui::PushStyleColor(ImGuiCol_Button, pal::accent(0.45f));
        ImGui::PushID(i);
        if (ImGui::SmallButton(b[i].name)) tuneFreq(a, b[i].mhz);
        ImGui::PopID();
        if (here) ImGui::PopStyleColor();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s on %s: dial %.4f MHz (upper sideband)", dect2::ftxModeName(mode), b[i].name, b[i].mhz);
        flowNext(4 * gUi);
    }
    flowEnd();
}

// The sub-mode and the T/R period of the modes that have a choice (JT65 A B C, Q65 A .. E and 15 .. 300 s, FST4 / FST4W 15 .. 1800 s, MSK144 15 / 30 s),
// remembered in the settings and handed to the decoder every frame.
struct ModeOpt { int sub; double per; bool autoOn; };
ModeOpt& modeOpt(int m) {
    static ModeOpt o[dect2::kFtxModes] = {{0, 0, true}, {0, 0, true}, {0, 0, true}, {0, 0, true}, {0, 60, true}, {0, 60, true}, {0, 60, true}, {0, 60, true}, {0, 15, true}, {0, 120, true}, {0, 60, true}};
    static bool loaded = false;
    if (!loaded) {
        loaded = true;
        for (int k = 4; k < dect2::kFtxModes; k++) {
            char key[24];
            snprintf(key, sizeof key, "ftxSub%d", k); o[k].sub = (int)plat::prefs().getI(key, o[k].sub);
            snprintf(key, sizeof key, "ftxPer%d", k); o[k].per = (double)plat::prefs().getI(key, (long)o[k].per);
            snprintf(key, sizeof key, "ftxAuto%d", k); o[k].autoOn = plat::prefs().getB(key, true);
        }
    }
    return o[m];
}

void modeOptions(App& a, int only, const dect2::HfdigFtxTelemetry& f) {
    using namespace dect2;
    HfdigFtx& dec = a.engine.hfdig().ftx();
    auto save = [&](int m) {
        char key[24];
        snprintf(key, sizeof key, "ftxSub%d", m); plat::prefs().setI(key, modeOpt(m).sub);
        snprintf(key, sizeof key, "ftxPer%d", m); plat::prefs().setI(key, (long)modeOpt(m).per);
        snprintf(key, sizeof key, "ftxAuto%d", m); plat::prefs().setB(key, modeOpt(m).autoOn);
    };
    auto periodCombo = [&](int m, const double* list, int n, const char* id) {
        ModeOpt& o = modeOpt(m);
        char cur[16];
        snprintf(cur, sizeof cur, "%g s", o.per);
        ImGui::SetNextItemWidth(78 * gUi);
        if (ImGui::BeginCombo(id, cur)) {
            for (int i = 0; i < n; i++) {
                char b[16];
                snprintf(b, sizeof b, "%g s", list[i]);
                if (ImGui::Selectable(b, std::fabs(list[i] - o.per) < 0.5)) { o.per = list[i]; o.autoOn = false; save(m); }
            }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s: the length of the transmit / receive periods", ftxModeName(m));
    };
    auto subCombo = [&](int m, const char* const* names, int n, const char* id) {
        ModeOpt& o = modeOpt(m);
        ImGui::SetNextItemWidth(52 * gUi);
        if (ImGui::BeginCombo(id, names[std::max(0, std::min(n - 1, o.sub))])) {
            for (int i = 0; i < n; i++) if (ImGui::Selectable(names[i], i == o.sub)) { o.sub = i; o.autoOn = false; save(m); }
            ImGui::EndCombo();
        }
    };
    static const char* const abc[] = {"A", "B", "C"};
    static const char* const ae[] = {"A", "B", "C", "D", "E"};
    static const double q65p[] = {15, 30, 60, 120, 300}, fstp[] = {15, 30, 60, 120, 300, 900, 1800}, mskp[] = {15, 30};
    auto label = [&](const char* t) { ImGui::AlignTextToFramePadding(); ImGui::TextDisabled("%s", t); ImGui::SameLine(0, 4 * gUi); };
    // The one mode on screen: Auto (the default), the options under Advanced. With several modes listed the options stay as they are.
    const bool single = only >= 4 && only < kFtxModes && only != 5;
    if (single) {
        const int m = only;
        ModeOpt& o = modeOpt(m);
        if (ImGui::Checkbox(tr("Auto##ftx"), &o.autoOn)) { char key[24]; snprintf(key, sizeof key, "ftxAuto%d", m); plat::prefs().setB(key, o.autoOn); }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Listens with every sub-mode and period at once and shows what decodes; a wrong one fails its check. Uses more CPU than one setting."));
        flowNext(6 * gUi);
        ImGui::AlignTextToFramePadding();
        if (!o.autoOn) ImGui::TextDisabled("%s", tr("manual settings (Advanced)"));
        else if (!f.autoFound[m]) ImGui::TextDisabled("%s", tr("Auto: listening on every setting"));
        else {
            static const char* const ae2[] = {"A", "B", "C", "D", "E", "F", "G"};
            const int sb = std::max(0, std::min(6, f.autoSub[m]));
            if (m == 7 || m == 8 || m == 9) ImGui::TextDisabled(tr("Found: %g s"), f.autoPeriod[m]);
            else if (m == 6) ImGui::TextDisabled(tr("Found: %s, %g s"), ae2[sb], f.autoPeriod[m]);
            else ImGui::TextDisabled(tr("Found: %s"), ae2[sb]);
        }
        flowEnd();
    }
    const bool showManual = !single || ImGui::TreeNode(trw("Advanced##ftxopt"));
    if (showManual) {
    if (only < 0 || only == 4) { label("JT65"); subCombo(4, abc, 3, "##jt65sub"); if (ImGui::IsItemHovered()) ImGui::SetTooltip("JT65 sub-mode: A, B and C have tone spacings of 2.7, 5.4 and 10.8 Hz"); flowNext(10 * gUi); }
    if (only < 0 || only == 10) { static const char* const ag[] = {"A", "B", "C", "D", "E", "F", "G"}; label("JT4"); subCombo(10, ag, 7, "##jt4sub"); if (ImGui::IsItemHovered()) ImGui::SetTooltip("JT4 sub-mode: A to G have tone spacings of 4.4 Hz doubling up to 280 Hz"); flowNext(10 * gUi); }
    if (only < 0 || only == 6) { label("Q65"); subCombo(6, ae, 5, "##q65sub"); flowNext(4 * gUi); periodCombo(6, q65p, 5, "##q65per"); flowNext(10 * gUi); }
    if (only < 0 || only == 7) { label("FST4"); periodCombo(7, fstp, 7, "##fst4per"); flowNext(10 * gUi); }
    if (only < 0 || only == 7) { label("FST4W"); periodCombo(9, fstp, 7, "##fst4wper"); flowNext(10 * gUi); }
    if (only < 0 || only == 8) { label("MSK144"); periodCombo(8, mskp, 2, "##mskper"); flowNext(10 * gUi); }
        if (single) { flowEnd(); ImGui::TextDisabled("%s", tr("Changing one of these turns Auto off.")); ImGui::TreePop(); }
    }
    for (int m = 4; m < kFtxModes; m++) dec.setAutoOption(m, single && m == only && modeOpt(m).autoOn);
    for (int m = 4; m < kFtxModes; m++) dec.setModeOption(m, modeOpt(m).sub, modeOpt(m).per);
}

void hfdigFtxTab(App& a, const dect2::HfdigTelemetry& t) {
    using namespace dect2;
    if (!S.loaded) { S.loaded = true; S.map.zoom = (int)plat::prefs().getI("ftxZoom", 3); }
    const HfdigFtxTelemetry& f = t.ftx;
    HfdigFtx& dec = a.engine.hfdig().ftx();
    udpPump(f);
    // the modes and the filter; an entry of one mode (FT8, FT4, FT2, WSPR) decodes and shows only that one
    const SubMode* sm = curSub(a);
    const int only = hfdigMultiBandActive() ? -1 : (sm ? sm->sel : -1);   // the monitor lists every mode of every band in one list
    if (only >= 0) S.filter = only + 1;
    { void hfdigHopPanel(App& a, int mode); if (!hfdigMultiBandActive()) hfdigHopPanel(a, only >= 0 && only < kFtxModes ? only : -1); }   // band hopping (hfdig_hop_ui.cpp)
    hamBandOpenPanel();   // when is the band open (ham/ham_events_ui.h)
    for (int m = 0; m < kFtxModes && only < 0; m++) {
        bool on = dec.enabled(m);
        ImGui::PushStyleColor(ImGuiCol_CheckMark, modeColour(m));
        if (ImGui::Checkbox(ftxModeName(m), &on)) dec.setEnabled(m, on);
        ImGui::PopStyleColor();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Decode %s (%g s slots)", ftxModeName(m), ftxPeriod(m));
        flowNext(10 * gUi);
    }
    bool mir = dec.mirrored();
    if (ImGui::Checkbox("Upside down too", &mir)) dec.setMirrored(mir);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Also look for signals sent on the lower sideband (their tones run backwards). FT8, FT4, FT2 and WSPR only: the other modes expect upper sideband.");
    flowNext(14 * gUi);
    bool early = dec.earlyDecode();
    if (ImGui::Checkbox("Early decode", &early)) dec.setEarlyDecode(early);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("FT8 and FT4: a first decode a few seconds before the slot ends, marked (early) and replaced by the full decode.");
    flowNext(14 * gUi);
    udpSettingsUi();
    flowNext(14 * gUi);
    if (only < 0) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("Show"); ImGui::SameLine(0, 5 * gUi);
        ImGui::SetNextItemWidth(78 * gUi);
        if (ImGui::BeginCombo("##ftxfilter", S.filter == 0 ? "all" : ftxModeName(S.filter - 1))) {
            if (ImGui::Selectable("all", S.filter == 0)) S.filter = 0;
            for (int i = 0; i < kFtxModes; i++) if (ImGui::Selectable(ftxModeName(i), i + 1 == S.filter)) S.filter = i + 1;
            ImGui::EndCombo();
        }
        flowNext(10 * gUi);
    }
    ImGui::Checkbox("CQ only", &S.cqOnly);
    flowNext(10 * gUi);
    if (ImGui::Button("Clear")) a.engine.hfdig().clearResults(8);   // the decodes the receiver keeps (also in the results file)
    flowEnd();
    modeOptions(a, only, f);
    flowEnd();
    hfdigMultiBandPanel(a, t);
    if (kit::collapsingSection(tr("My location"), false)) {   // the one receiver position of the whole program (ADS-B, passes, maps), also set here (#453)
        ImGui::AlignTextToFramePadding();
        receiverPositionFields(a);
        if (!receiverLocationSet()) { ImGui::SameLine(); ImGui::TextColored(pal::warnAmber(), "%s", tr("not set")); }
        ImGui::TextDisabled("%s", tr("The same position as in every other mode (ADS-B antenna position, Passes, Map). It is marked on the map below."));
    }
    bandButtons(a, only >= 0 ? only : 0);
    d40FtxCard(a, f);   // 4.0: heard stations, band summary, clear TX frequency (app/d40)
    // the clock
    {
        char now[16];
        utcText(f.nowUtc, now, sizeof now);
        const char* src = f.timeMode == 1 ? "recording start" : f.timeMode == 2 ? "searching the slots" : f.timeMode == 3 ? "slots found from the signals" : "system clock";
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("UTC"); ImGui::SameLine(0, 5 * gUi);
        ImGui::PushFont(a.mono, 0); ImGui::TextUnformatted(f.nowUtc > 0 ? now : "--:--:--"); ImGui::PopFont();
        ImGui::SameLine(0, 6 * gUi); ImGui::TextDisabled("(%s)", src);
        flowNext(14 * gUi);
        if (f.clockN > 0) {
            char b[96];
            snprintf(b, sizeof b, "DT %+.2f s, spread %.2f s, %d decodes", f.clockErr, f.dtSpread, f.clockN);
            if (f.clockWarn) ImGui::TextColored(pal::warnAmber(), "clock off by %+.1f s: set the computer clock (decodes still work to 2.5 s)", f.clockErr);
            else ImGui::TextDisabled("%s", b);
            if (f.clockTrim != 0.f) { ImGui::SameLine(0, 10 * gUi); ImGui::TextColored(pal::warnAmber(), tr("computer clock corrected by %+.1f s"), f.clockTrim); }
        } else ImGui::TextDisabled("no decodes yet");
        flowEnd();
        std::string last;
        for (int m = 0; m < kFtxModes; m++) {
            if (!f.slots[m] || (only >= 0 && m != only && !(only == 7 && m == 9))) continue;
            char tm[16], b[80];
            utcText(f.lastSlotUtc[m], tm, sizeof tm);
            snprintf(b, sizeof b, "%s%s %s: %d (%.0f ms)", last.empty() ? "" : "   ", ftxModeName(m), tm, f.lastSlotCount[m], f.decodeMs[m]);
            last += b;
        }
        if (!last.empty()) { ImGui::TextDisabled("last slots"); ImGui::SameLine(0, 6 * gUi); ImGui::PushFont(a.mono, 0); ImGui::TextUnformatted(last.c_str()); ImGui::PopFont(); }
    }
    if (only >= 0) {   // FT8 / FT4 / FT2: decodes and map; WSPR: spots and map
        if (S.view > 1) S.view = 0;
        subNav("ftxv1", S.view, {only == 3 ? "Spots" : "Decodes", "Map"});
        if (S.view == 0) decodeTable(a, f, only == 3);
        else { const ImVec2 av = ImGui::GetContentRegionAvail(); if (av.x > 60 && av.y > 60) mapView(a, f, av); }
        return;
    }
    subNav("ftxv", S.view, {"Decodes", "Map", "WSPR spots"});
    if (S.view == 0) decodeTable(a, f, false);
    else if (S.view == 1) {
        const ImVec2 av = ImGui::GetContentRegionAvail();
        if (av.x > 60 && av.y > 60) mapView(a, f, av);
    } else decodeTable(a, f, true);
}
