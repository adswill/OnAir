// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// CATS (balloon packet radio, #643) screens (receive only): the decoded packets (time, callsign and SSID, position, altitude, comment) and the events.
#include "dect2/common/time_fmt.h"
#include "app.h"
#include "gfx/gfx.h"
#include "i18n/i18n.h"
#include "dect2/cats/cats_rx.h"
#include "dect2/cats/cats_tel.h"
#include "dect2/net/felinet.h"
#include "../adsb/adsb_map.h"
#include "ui/kit/theme_tokens.h"
#include "ui/ui_common.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace {

struct State { int view = 0; adsbmap::View map; bool follow = true; bool loaded = false; } S;

bool live(const App& a) { return a.rx.standard == 901; }   // the engine reports its standard code minus one

void presets(App& a) {
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", tr("CATS: 9600 bd 2-FSK, the frequency is set in the tuning bar"));
    flowNext(8 * gUi);
    char cl[40]; snprintf(cl, sizeof cl, "%s##catsclr", tr("Clear"));
    if (ImGui::Button(cl)) a.engine.cats().clearResults();
    flowEnd();
}

void packetsView(App& a) {
    const auto& pk = a.rx.cats.packets;
    if (!ImGui::BeginTable("##catsp", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_BordersInnerV, ImVec2(0, ImGui::GetContentRegionAvail().y))) return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("UTC"); ImGui::TableSetupColumn(tr("Callsign")); ImGui::TableSetupColumn(tr("Position")); ImGui::TableSetupColumn(tr("Altitude"));
    ImGui::TableSetupColumn(tr("Comment"), ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableHeadersRow();
    for (const auto& p : pk) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn(); ImGui::TextDisabled("%s", dect2::timefmt::clock(p.utc).c_str());
        ImGui::TableNextColumn(); ImGui::Text("%s-%d", p.callsign.c_str(), p.ssid);
        ImGui::TableNextColumn(); if (p.hasGps) ImGui::Text("%.5f, %.5f", p.lat, p.lon); else ImGui::TextDisabled("-");
        ImGui::TableNextColumn(); if (p.hasGps) ImGui::Text("%.0f m", p.altM); else ImGui::TextDisabled("-");
        ImGui::TableNextColumn(); ImGui::PushTextWrapPos(0); ImGui::TextUnformatted(p.comment.c_str()); ImGui::PopTextWrapPos();
    }
    ImGui::EndTable();
    if (pk.empty()) ImGui::TextDisabled("%s", tr("no packet yet"));
}

void eventsView(App& a) {
    const auto& ev = a.rx.cats.events;
    if (!ImGui::BeginTable("##catse", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_BordersInnerV, ImVec2(0, ImGui::GetContentRegionAvail().y))) return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("UTC"); ImGui::TableSetupColumn(tr("Event"), ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableHeadersRow();
    for (const auto& e : ev) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn(); ImGui::TextDisabled("%s", dect2::timefmt::clock(e.utc).c_str());
        ImGui::TableNextColumn(); ImGui::PushTextWrapPos(0); ImGui::TextUnformatted(e.text.c_str()); ImGui::PopTextWrapPos();
    }
    ImGui::EndTable();
    if (ev.empty()) ImGui::TextDisabled("%s", tr("nothing heard yet"));
}

// the balloon's track: one point per packet with a position, oldest to newest, the newest one labelled
void trackView(App& a) {
    const auto& pk = a.rx.cats.packets;   // newest first
    if (!S.loaded) { S.loaded = true; S.map.zoom = 8; }
    const ImVec2 size(ImGui::GetContentRegionAvail().x, std::max(120.f, ImGui::GetContentRegionAvail().y));
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    std::vector<const dect2::CatsPacketRow*> pts;
    for (size_t i = pk.size(); i-- > 0;) if (pk[i].hasGps) pts.push_back(&pk[i]);
    if (S.follow && !pts.empty()) {
        double la0 = 90, la1 = -90, lo0 = 180, lo1 = -180;
        for (const auto* p : pts) { la0 = std::min(la0, p->lat); la1 = std::max(la1, p->lat); lo0 = std::min(lo0, p->lon); lo1 = std::max(lo1, p->lon); }
        S.map.lat = (la0 + la1) / 2; S.map.lon = (lo0 + lo1) / 2;
        const double span = std::max(0.005, std::max(lo1 - lo0, (la1 - la0) * 1.4));
        S.map.zoom = std::max(2, std::min(14, (int)std::floor(std::log2(0.7 * size.x * 360.0 / (256.0 * span)))));
    }
    const double lat0 = S.map.lat, lon0 = S.map.lon; const int zoom0 = S.map.zoom;
    adsbmap::draw(S.map, size);
    adsbmap::fullCorner(p0, size);
    if (S.map.lat != lat0 || S.map.lon != lon0 || S.map.zoom != zoom0) S.follow = false;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(p0, ImVec2(p0.x + size.x, p0.y + size.y), true);
    const ImU32 col = kit::u32(kit::tokens().warn);
    ImVec2 prev(0, 0);
    for (size_t i = 0; i < pts.size(); i++) {
        const ImVec2 q = adsbmap::project(pts[i]->lat, pts[i]->lon);
        if (i) dl->AddLine(prev, q, (col & 0x00FFFFFF) | (140u << 24), 1.5f * gUi);
        const bool last = i + 1 == pts.size();
        dl->AddCircleFilled(q, (last ? 5.f : 2.5f) * gUi, col);
        if (last) {
            dl->AddCircle(q, 5.f * gUi, adsbmap::tint(adsbmap::panelColour(), 200));
            const unsigned t = adsbmap::overlayText();
            char b[96]; snprintf(b, sizeof b, "%s-%d  %.0f m", pts[i]->callsign.c_str(), pts[i]->ssid, pts[i]->altM);
            dl->AddText(ImVec2(q.x + 9 * gUi, q.y - 7 * gUi), adsbmap::tint(t, 230), b);
        }
        prev = q;
    }
    dl->PopClipRect();
    ImGui::SetCursorScreenPos(ImVec2(p0.x + 8 * gUi, p0.y + 8 * gUi));
    mapCornerButtons(S.map, S.follow, "never the position itself");
    ImGui::SetCursorScreenPos(ImVec2(p0.x + 8 * gUi, p0.y + size.y - ImGui::GetTextLineHeight() - 6 * gUi));
    if (pts.empty()) adsbmap::legend(size.x, "%s", tr("no position yet"));
    else adsbmap::legend(size.x, "%zu positions", pts.size());
    ImGui::SetCursorScreenPos(ImVec2(p0.x, p0.y + size.y));
    ImGui::Dummy(ImVec2(0, 0));
}

// altitude against time: one point per packet with a position (the balloon's climb and descent)
void altitudeView(App& a) {
    const auto& pk = a.rx.cats.packets;
    std::vector<const dect2::CatsPacketRow*> pts;
    for (size_t i = pk.size(); i-- > 0;) if (pk[i].hasGps) pts.push_back(&pk[i]);
    const ImVec2 size(ImGui::GetContentRegionAvail().x, std::max(120.f, ImGui::GetContentRegionAvail().y));
    ImGui::InvisibleButton("##catsalt", size);
    const ImVec2 p0 = ImGui::GetItemRectMin(), p1 = ImGui::GetItemRectMax();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const unsigned bg = adsbmap::panelColour(), tx = adsbmap::overlayText();
    const ImU32 txt = adsbmap::tint(tx, 220);
    dl->AddRectFilled(p0, p1, adsbmap::tint(bg, 255));
    if (pts.size() < 2) { dl->AddText(ImVec2(p0.x + 10 * gUi, p0.y + 10 * gUi), txt, tr("needs two packets with a position")); return; }
    double aMax = 100, t0 = (double)pts.front()->utc, t1 = (double)pts.back()->utc;
    for (const auto* p : pts) aMax = std::max(aMax, p->altM);
    aMax = std::ceil(aMax / 1000.0) * 1000.0;
    if (t1 <= t0) t1 = t0 + 1;
    const float l = p0.x + 52 * gUi, r = p1.x - 12 * gUi, t = p0.y + 12 * gUi, b = p1.y - 24 * gUi;
    for (int i = 0; i <= 4; i++) {
        const float y = b - (b - t) * i / 4.f; char lb[24]; snprintf(lb, sizeof lb, "%.0f m", aMax * i / 4);
        dl->AddLine(ImVec2(l, y), ImVec2(r, y), adsbmap::tint(tx, 50));
        dl->AddText(ImVec2(p0.x + 4 * gUi, y - 7 * gUi), txt, lb);
    }
    dl->AddText(ImVec2(l, b + 4 * gUi), txt, dect2::timefmt::clock((int64_t)t0).c_str());
    const std::string te = dect2::timefmt::clock((int64_t)t1);
    dl->AddText(ImVec2(r - ImGui::CalcTextSize(te.c_str()).x, b + 4 * gUi), txt, te.c_str());
    const ImU32 col = kit::u32(kit::tokens().warn);
    ImVec2 prev(0, 0);
    for (size_t i = 0; i < pts.size(); i++) {
        const ImVec2 q(l + (float)((pts[i]->utc - t0) / (t1 - t0)) * (r - l), b - (float)(pts[i]->altM / aMax) * (b - t));
        if (i) dl->AddLine(prev, q, col, 1.5f * gUi);
        dl->AddCircleFilled(q, 2.5f * gUi, col);
        prev = q;
    }
}

void tab(App& a) {
    presets(a);
    ImGui::Spacing();
    subNav("catsv", S.view, {"Packets", "Events", "Track", "Altitude"});
    if (!live(a)) { ImGui::TextDisabled("%s", a.engine.running() ? tr("starting") : tr("stopped")); return; }
    if (S.view == 0) packetsView(a); else if (S.view == 1) eventsView(a); else if (S.view == 2) trackView(a); else altitudeView(a);
}

void list(App& a) {
    if (!live(a)) { ImGui::TextDisabled("%s", a.engine.running() ? tr("starting") : tr("stopped")); return; }
    const auto& ev = a.rx.cats.events;
    for (const auto& e : ev) { ImGui::PushFont(a.mono, 0); ImGui::TextDisabled("%s", dect2::timefmt::clock(e.utc).c_str()); ImGui::PopFont(); ImGui::SameLine(); ImGui::PushTextWrapPos(0); ImGui::TextUnformatted(e.text.c_str()); ImGui::PopTextWrapPos(); }
    if (ev.empty()) ImGui::TextDisabled("%s", tr("nothing heard yet"));
}

void receiver(App& a) {
    if (!live(a)) { ImGui::TextDisabled("%s", a.engine.running() ? tr("starting") : tr("stopped")); return; }
    const dect2::CatsTelemetry& t = a.rx.cats;
    auto kv = [&](const char* k, const char* fmt, auto... x) { ImGui::TextDisabled("%s", k); kvColumn(130 * gUi); ImGui::PushFont(a.mono, 0); ImGui::PushTextWrapPos(0); ImGui::Text(fmt, x...); ImGui::PopTextWrapPos(); ImGui::PopFont(); };
    kv(tr("state"), "%s", dect2::catsSummary(t).c_str());
    kv(tr("input"), "%.3f Msps, %.1f dBFS", t.inputRate / 1e6, t.levelDb);
    kv(tr("signal time"), "%.1f s", t.timeSec);
    ImGui::Spacing();
    dect2::FeedConfig& fc = a.feeds;
    const bool tlsOk = dect2::felinet::available();
    if (!tlsOk) ImGui::BeginDisabled();
    bool on = fc.felinetOn && tlsOk;
    if (ImGui::Checkbox(tr("Upload to FELiNET (aprs.fi)"), &on)) { fc.felinetOn = on; applyFelinet(fc); saveFeedPrefs(a); }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", tr("Sends the CATS packets you receive to felinet.cats.radio, which feeds aprs.fi. This uploads what you receive to a public service. Uses your callsign from Settings > Station."));
    if (!tlsOk) { ImGui::EndDisabled(); ImGui::TextDisabled("%s", tr("This build has no TLS, so the upload is not available.")); }
    else if (fc.felinetOn) {
        const dect2::felinet::Status st = dect2::felinet::status();
        if (fc.aprsCall.empty()) ImGui::TextColored(pal::warnAmber(), "%s", tr("Set your callsign in Settings > Station first."));
        kv(tr("FELiNET"), "%s, %llu sent%s%s", st.connected ? tr("connected") : tr("not connected"), (unsigned long long)st.sent, st.lastError.empty() ? "" : ", ", st.lastError.c_str());
    }
}

void status(App& a) {
    const bool run = a.engine.running(), on = live(a);
    const SignalStats& st = a.spec.stats;
    const AdcStatus adc = classifyAdc(st.rmsDbfs, st.peak, st.clipFraction);
    StatusPanel panel;
    lamp("IQ", run ? (adc == AdcStatus::Overload ? 3 : (adc == AdcStatus::Good ? 1 : 2)) : 0, (int)Ic::Wave); flowNext(12 * gUi);
    lamp(tr("Packets"), !on ? 0 : a.rx.cats.dataValid ? 1 : 0); flowNext(10 * gUi);
    ImGui::TextDisabled("|"); flowNext(10 * gUi);
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", tr("State")); ImGui::SameLine(0, 5 * gUi);
    ImGui::PushFont(a.mono, 0); ImGui::TextUnformatted(!on ? (run ? tr("starting") : tr("stopped")) : dect2::catsSummary(a.rx.cats).c_str()); ImGui::PopFont();
}

void summary(const App& a, std::string& l1, std::string& l2) {
    l1 = "CATS";
    if (live(a)) l2 = dect2::catsSummary(a.rx.cats);
}

} // namespace

extern const ModeUi kCatsUi;
const ModeUi kCatsUi = {.sideTitle = "EVENTS", .tabName = "CATS", .tabIcon = Ic::Radio, .tab = tab, .receiver = receiver, .list = list, .status = status, .summary = summary};
