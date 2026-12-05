// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Thuraya (GMR-1) screens: the spot beams (system information: network, satellite and beam positions, neighbour beams, carrier lists,
// timers, power control), the carriers watched (role, signal, traffic), the event log (system, paging counts, assignments, cell broadcast,
// signalling seen in the clear) and the cell broadcast texts. Receive only. Identities, voice and short messages are never shown.
#include "app.h"
#include "../panels/automation_internal.h"
#include "dect2/thuraya/thuraya_rx.h"
#include "dect2/thuraya/thuraya_tel.h"
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <string>

namespace {

struct State {
    int view = 0;          // 0 beams, 1 carriers, 2 events, 3 cell broadcast, 4 investigate
    int beam = 0;
    int kinds = 0x7F;      // event kinds shown (bit per kind)
    int maxCarriers = 24;
    bool loaded = false;
    bool sweep = false;    // step the dial across the whole Thuraya downlink band
    int sweepStep = 0, sweepDwell = 60;
    double sweepAt = 0;
};

// the dial frequencies that cover 1525 - 1559 MHz (the Thuraya / L-band MSS downlink) with 80 % of the sample rate each
std::vector<double> sweepPlan(double rate) {
    std::vector<double> c;
    const double span = std::max(0.8 * rate, 0.5e6), lo = 1525e6, hi = 1559e6;
    for (double f = lo + span / 2; f - span / 2 < hi; f += span) c.push_back(f);
    return c;
}
State S;

bool live(const App& a) { return a.rx.standard == 912; }   // the engine reports its standard code minus one (engine standard 913)

void loadState() {
    if (S.loaded) return;
    S.loaded = true;
    S.maxCarriers = (int)plat::prefs().getI("thurayaMaxCarriers", 24);
}

void kvRow(const App& a, const char* k, const char* fmt, ...) {
    ImGui::TextDisabled("%s", tr(k)); kvColumn(150 * gUi);
    char b[512];
    va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
    ImGui::PushFont(a.mono, 0); ImGui::PushTextWrapPos(0); ImGui::TextUnformatted(b); ImGui::PopTextWrapPos(); ImGui::PopFont();
}

const char* roleName(int r) {
    switch (r) {
    case 1: return "broadcast (BCCH)";
    case 2: return "traffic";
    case 3: return "paging / access";
    default: return "unknown";
    }
}

const char* kindName(int k) {
    static const char* n[] = {"system", "paging", "assignment", "reject", "cell broadcast", "clear signalling", "ciphered", "traffic"};
    return k >= 0 && k < 8 ? n[k] : "?";
}

ImVec4 kindCol(int k) {
    switch (k) {
    case 1: return pal::accent();      // paging
    case 2: return pal::okGreen();     // assignment
    case 3: return pal::badRed();      // reject
    case 4: return pal::warnAmber();   // cell broadcast
    case 5: return pal::heading();     // clear signalling
    default: return ImGui::GetStyleColorVec4(ImGuiCol_Text);
    }
}

const char* reportingName(int v) {   // segment 3I "Position Reporting Required" (04.008 11.5.2.82)
    switch (v) {
    case 0: return "required";
    case 1: return "optional";
    case 2: return "no reporting";
    default: return "GPS forbidden";
    }
}

std::string lonText(double e) { char b[24]; snprintf(b, sizeof b, "%.1f %s", std::fabs(e), e >= 0 ? "E" : "W"); return b; }
std::string latText(double n) { char b[24]; snprintf(b, sizeof b, "%.1f %s", std::fabs(n), n >= 0 ? "N" : "S"); return b; }
double mhz(int arfcn) { return (1525.0e6 + 31250.0 * arfcn) / 1e6; }

std::string listText(const std::vector<int>& v) {
    std::string s;
    for (size_t i = 0; i < v.size(); i++) { if (i) s += ", "; s += std::to_string(v[i]); }
    return s.empty() ? "-" : s;
}

void beamView(const App& a, const dect2::ThurayaTelemetry& t) {
    if (t.beams.empty()) {
        ImGui::TextDisabled("%s", t.state >= 1 ? tr("carriers found, looking for a broadcast carrier (FCCH)") : tr("listening (tune 1525 - 1559 MHz)"));
        return;
    }
    if (t.beams.size() > 1) {
        std::vector<std::string> names;
        for (auto& b : t.beams) names.push_back(std::to_string(b.arfcn));
        S.beam = std::clamp(S.beam, 0, (int)t.beams.size() - 1);
        ImGui::SetNextItemWidth(140 * gUi);
        if (ImGui::BeginCombo("##thb", names[(size_t)S.beam].c_str())) {
            for (int i = 0; i < (int)names.size(); i++) if (ImGui::Selectable(names[(size_t)i].c_str(), i == S.beam)) S.beam = i;
            ImGui::EndCombo();
        }
    } else S.beam = 0;
    const dect2::ThurayaBeam& b = t.beams[(size_t)S.beam];
    const dect2::gmr1::SystemInfo& s = b.si;
    ImGui::BeginChild("##thbeam", ImVec2(0, 0));
    kvRow(a, "broadcast carrier", "%d  (%.5f MHz)", b.arfcn, mhz(b.arfcn));
    if (b.fn >= 0) kvRow(a, "frame number", "%d", b.fn);
    if (s.has3A) {
        kvRow(a, "network", "%03d-%02d   location area %d", s.mcc, s.mnc, s.lac);
        kvRow(a, "satellite", "%d at %s %s, radius %.1f km (system %d)", s.satId, latText(s.satLat).c_str(), lonText(s.satLonEast).c_str(), s.satRadiusKm, s.systemId);
        kvRow(a, "beam centre", "%s %s", latText(s.beamLat).c_str(), lonText(s.beamLonEast).c_str());
        kvRow(a, "reselection timer", "%d min", s.reselTimerMin);
    }
    if (s.has1A) {
        kvRow(a, "access", "%s%s%s, classes 0x%04X, max %d retransmissions", s.cellBarred ? tr("barred") : tr("open"), s.testCell ? ", test cell" : "",
              s.priorityAccess ? ", priority access" : "", s.accessClasses, s.maxRetrans);
        kvRow(a, "versions", "class 2 v%d, class 3 v%d%s", s.class2Version, s.class3Version, s.gbchPresent ? ", GPS broadcast channel present" : "");
        kvRow(a, "timing", "frame offset %d slots, symbol offset %d, frequency offset %d Hz, rotation %d frames", s.frameTsOffset, s.symbolOffset, s.freqOffsetHz, s.randomisationFrames);
    }
    if (s.has2A) {
        kvRow(a, "BCCH", "timeslot %d, SIRFN delay %d", s.bcchStn, s.sirfnDelay);
        kvRow(a, "paging / access", "paging config %d, %d page occurrences, BACH config 0x%02X, RACH offset %d slots", s.pchConfig, s.nPageOccurrences, s.bachConfig, s.rachTsOffset);
        kvRow(a, "selection", "RX level min %.1f dB, spot beam selection power %.1f dB, IMSI attach %s", s.rxlevSelectMinDb, s.sbSelectionPowerDb, s.imsiAttach ? tr("yes") : tr("no"));
    }
    if (s.has3I) {
        kvRow(a, "cell broadcast", s.cbchArfcn != 2047 ? "config %d on carrier %d, timeslot %d" : "config %d (none)", s.cbchConfig, s.cbchArfcn, s.cbchTs);
        kvRow(a, "timers", "pause %.1f s, RACH access %.1f s, alert %d s, page %d s, periodic update %d min", s.pauseTimeSec, s.rachAccessTimerSec, s.alertTimerSec, s.pageTimerSec, s.periodicLuMin);
        kvRow(a, "GPS", "update every %d min or %d km, position age %d min (paging %d min), position reporting %s%s", s.gpsUpdateTimerMin, s.gpsUpdateDistKm, s.gpsPositionAgeMin, s.pageGpsPositionAgeMin, reportingName(s.positionReporting), s.almanacOnPch ? ", almanac on the paging channel" : "");
    }
    if (s.radioLinkTimeout >= 0) kvRow(a, "radio link timeout", "%d", s.radioLinkTimeout);
    if (s.nConcurrent > 0) {
        std::string c;
        for (auto& x : s.concurrent) { char q[80]; snprintf(q, sizeof q, "%s%d (sat %d, %03d-%02d)", c.empty() ? "" : ", ", x.arfcn, x.satId, x.mcc, x.mnc); c += q; }
        kvRow(a, "concurrent BCCHs", "%d: %s", s.nConcurrent, c.empty() ? "(list not complete)" : c.c_str());
    }
    if (!s.ccchList.empty()) kvRow(a, "CCCH carriers", "%s", listText(s.ccchList).c_str());
    if (!s.agchList.empty()) kvRow(a, "AGCH carriers", "%s", listText(s.agchList).c_str());
    if (!s.bcchFullList.empty()) kvRow(a, "BCCH list", "%s", listText(s.bcchFullList).c_str());
    if (s.hasNeighbours && ImGui::BeginTable("##thnb", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_BordersInnerH)) {
        ImGui::TableSetupColumn(tr("Neighbour")); ImGui::TableSetupColumn(tr("Carrier")); ImGui::TableSetupColumn("MHz");
        ImGui::TableSetupColumn(tr("BCCH slot / frame")); ImGui::TableSetupColumn(tr("Centre offset"), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();
        static const char* dirs[6] = {"N", "NE", "SE", "S", "SW", "NW"};
        for (size_t i = 0; i < s.neighbours.size(); i++) {
            const auto& n = s.neighbours[i];
            ImGui::TableNextRow();
            ImGui::TableNextColumn(); ImGui::TextUnformatted(i < 6 ? dirs[i] : "?");
            if (n.arfcn < 0) { ImGui::TableNextColumn(); ImGui::TextDisabled("%s", tr("none")); ImGui::TableNextColumn(); ImGui::TableNextColumn(); }
            else {
                ImGui::TableNextColumn(); ImGui::Text("%d", n.arfcn);
                ImGui::TableNextColumn(); ImGui::Text("%.5f", mhz(n.arfcn));
                ImGui::TableNextColumn(); ImGui::Text("%d / %d", n.bcchStn, n.relFrame);
            }
            ImGui::TableNextColumn();
            if (n.posKnown) ImGui::Text("%+.1f lat, %+.1f lon", n.latOff, n.lonOff); else ImGui::TextDisabled("-");
        }
        ImGui::EndTable();
    }
    if (s.hasPowerControl) {
        std::string p;
        for (auto& kv : s.powerControl) { if (!p.empty()) p += ", "; p += kv.first + " " + std::to_string(kv.second); }
        kvRow(a, "power control", "%s", p.c_str());
    }
    // the GPS broadcast channel (GBCH): GPS time, the GPS satellites in view of the beam, their Doppler, code phase and where they are
    const auto& g = b.gps;
    if (g.blocks > 0) {
        if (g.hasTime) kvRow(a, "GPS time", "%s  (%.3f s of the week, frame %d), orbits fitted at %s", dect2::gmr1::gpsWeekTime(g.towSec).c_str(), g.towSec,
                             g.frameNumber, dect2::gmr1::gpsWeekTime(g.fitTowSec).c_str());
        int msgs = 0;
        for (int i = 0; i < 32; i++) msgs += (g.messagesSeen >> i) & 1;
        kvRow(a, "GPS broadcast", "%d satellites in view, data set %d, %d of 32 messages (%llu blocks)", g.visible(), g.sequence, msgs, (unsigned long long)g.blocks);
        if (g.visible() > 0 && ImGui::BeginTable("##thgps", 6, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_BordersInnerH)) {
            ImGui::TableSetupColumn("PRN"); ImGui::TableSetupColumn(tr("Doppler")); ImGui::TableSetupColumn(tr("Code phase"));
            ImGui::TableSetupColumn(tr("Over")); ImGui::TableSetupColumn(tr("Height")); ImGui::TableSetupColumn(tr("Speed"), ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableHeadersRow();
            for (const auto& sv : g.sats) {
                if (sv.prn <= 0) continue;
                ImGui::TableNextRow();
                ImGui::TableNextColumn(); ImGui::Text("%d", sv.prn);
                ImGui::TableNextColumn(); if (sv.hasDoppler) ImGui::Text("%+.0f Hz", sv.dopplerHz); else ImGui::TextDisabled("-");
                ImGui::TableNextColumn(); if (sv.hasCodePhase) ImGui::Text("%+.3f us", sv.codePhaseUs); else ImGui::TextDisabled("-");
                if (sv.posKnown) {
                    ImGui::TableNextColumn(); ImGui::Text("%s %s", latText(sv.latDeg).c_str(), lonText(sv.lonEastDeg).c_str());
                    ImGui::TableNextColumn(); ImGui::Text("%.0f km", sv.altKm);
                    ImGui::TableNextColumn(); ImGui::Text("%.2f km/s", sv.speedKms);
                } else { for (int k = 0; k < 3; k++) { ImGui::TableNextColumn(); ImGui::TextDisabled("-"); } }
            }
            ImGui::EndTable();
        }
    }
    // the GPS almanac from the unused paging slots: every GPS satellite's orbit; where each one is now when the beam sends GPS time
    const auto& al = t.almanac;
    if (al.wordsReceived > 0) {
        kvRow(a, "GPS almanac", "%d satellites, week %d, reference time %d s (%llu words from the paging channel)", al.satellites(), al.weekNumber, al.toaSec,
              (unsigned long long)al.wordsReceived);
        if (al.satellites() > 0 && ImGui::BeginTable("##thalm", 7, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_BordersInnerH)) {
            ImGui::TableSetupColumn("PRN"); ImGui::TableSetupColumn(tr("Health")); ImGui::TableSetupColumn(tr("Eccentricity"));
            ImGui::TableSetupColumn(tr("Inclination")); ImGui::TableSetupColumn(tr("Orbit radius")); ImGui::TableSetupColumn(tr("Clock"));
            ImGui::TableSetupColumn(g.hasTime ? tr("Over (now)") : tr("Over (reference time)"), ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableHeadersRow();
            for (const auto& sv : al.sats) {
                if (!sv.valid) continue;
                ImGui::TableNextRow();
                ImGui::TableNextColumn(); ImGui::Text("%d", sv.prn);
                ImGui::TableNextColumn(); if (sv.health) ImGui::Text("0x%02X", sv.health); else ImGui::TextUnformatted(tr("ok"));
                ImGui::TableNextColumn(); ImGui::Text("%.4f", sv.e);
                ImGui::TableNextColumn(); ImGui::Text("%.2f", sv.inclDeg);
                ImGui::TableNextColumn(); ImGui::Text("%.0f km", sv.sqrtA * sv.sqrtA / 1000);
                ImGui::TableNextColumn(); ImGui::Text("%+.1f us", sv.af0 * 1e6);
                ImGui::TableNextColumn();
                double la = 0, lo = 0, h = 0;
                if (dect2::gmr1::almanacPosition(sv, g.hasTime ? g.towSec : sv.toaSec, la, lo, h)) ImGui::Text("%s %s", latText(la).c_str(), lonText(lo).c_str());
            }
            ImGui::EndTable();
        }
    }
    std::string segs;
    for (int i = 0; i < 19; i++) if (s.segmentsSeen & (1u << i)) { if (!segs.empty()) segs += " "; segs += dect2::gmr1::segmentName(i); }
    kvRow(a, "segments", "%s  (%llu blocks)", segs.c_str(), (unsigned long long)s.blocks);
    ImGui::EndChild();
}

void carrierView(const dect2::ThurayaTelemetry& t) {
    if (ImGui::BeginTable("##thc", 9, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_Resizable,
                          ImVec2(0, ImGui::GetContentRegionAvail().y))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        for (const char* h : {"Carrier", "MHz", "Role", "SNR", "Bursts", "CRC ok / bad", "Voice / data", "Signalling clear / ciphered", "Busy slots"})
            ImGui::TableSetupColumn(tr(h));
        ImGui::TableHeadersRow();
        for (const auto& c : t.carriers) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn(); if (c.arfcn) ImGui::Text("%d", c.arfcn); else ImGui::TextDisabled("?");
            ImGui::TableNextColumn(); ImGui::Text("%.5f", c.freqMhz);
            ImGui::TableNextColumn(); ImGui::TextUnformatted(tr(roleName(c.role)));
            ImGui::TableNextColumn(); ImGui::Text("%.1f dB", c.snrDb);
            ImGui::TableNextColumn(); ImGui::Text("%llu", (unsigned long long)c.bursts);
            ImGui::TableNextColumn(); ImGui::Text("%llu / %llu", (unsigned long long)c.crcOk, (unsigned long long)c.crcBad);
            ImGui::TableNextColumn(); ImGui::Text("%llu / %llu", (unsigned long long)c.voiceBursts, (unsigned long long)(c.data6 + c.data9));
            ImGui::TableNextColumn(); ImGui::Text("%llu / %llu", (unsigned long long)c.facchClear, (unsigned long long)c.facchCiphered);
            ImGui::TableNextColumn(); ImGui::Text("%d", c.activeSlots);
        }
        ImGui::EndTable();
    }
}

void eventView(const App& a, const dect2::ThurayaTelemetry& t) {
    for (int k = 0; k < 7; k++) {
        bool on = (S.kinds >> k) & 1;
        if (ImGui::Checkbox(tr(kindName(k)), &on)) S.kinds = on ? (S.kinds | (1 << k)) : (S.kinds & ~(1 << k));
        if (k < 6) ImGui::SameLine(0, 8 * gUi);
    }
    if (ImGui::BeginTable("##the", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit, ImVec2(0, ImGui::GetContentRegionAvail().y))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn(tr("Time")); ImGui::TableSetupColumn(tr("Carrier")); ImGui::TableSetupColumn(tr("Kind"));
        ImGui::TableSetupColumn(tr("What"), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();
        for (const auto& e : t.events) {
            if (!((S.kinds >> e.kind) & 1)) continue;
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            if (e.utc > 0) { const long long d = (long long)e.utc % 86400; ImGui::Text("%02lld:%02lld:%02lld", d / 3600, d / 60 % 60, d % 60); }   // UTC time of day (no gmtime_r on Windows)
            else ImGui::Text("%.1f s", e.timeSec);
            ImGui::TableNextColumn(); ImGui::Text("%d", e.arfcn);
            ImGui::TableNextColumn(); ImGui::TextColored(kindCol(e.kind), "%s", tr(kindName(e.kind)));
            ImGui::TableNextColumn(); ImGui::PushFont(a.mono, 0); ImGui::PushTextWrapPos(0); ImGui::TextUnformatted(e.text.c_str()); ImGui::PopTextWrapPos(); ImGui::PopFont();
        }
        ImGui::EndTable();
    }
}

void cbView(const App& a, const dect2::ThurayaTelemetry& t) {
    if (t.cbchTexts.empty()) { ImGui::TextDisabled("%s", tr("no cell broadcast page yet")); return; }
    ImGui::BeginChild("##thcb", ImVec2(0, 0));
    for (const auto& s : t.cbchTexts) {
        ImGui::PushFont(a.mono, 0); ImGui::PushTextWrapPos(0); ImGui::TextUnformatted(s.c_str()); ImGui::PopTextWrapPos(); ImGui::PopFont();
        ImGui::Separator();
    }
    ImGui::EndChild();
}

// ---- Investigate: what can be measured about the network itself (no person behind any of it) ----


// segment 1A access classes (GSM 04.08 10.5.2.29: a set bit bars the class): ordinary subscribers 0-9, emergency calls, and the special
// classes GSM reserves for the operator (11), security services (12), public utilities (13), emergency services (14) and operator staff (15)
std::string accessText(int ac, bool barredCell, bool priority) {
    if (barredCell) return "the whole beam is barred";
    std::string ord, spec;
    for (int i = 0; i <= 9; i++) if ((ac >> i) & 1) { if (!ord.empty()) ord += ","; ord += std::to_string(i); }
    static const char* nm[5] = {"operator use (11)", "security services (12)", "public utilities (13)", "emergency services (14)", "operator staff (15)"};
    for (int i = 11; i <= 15; i++) if ((ac >> i) & 1) { if (!spec.empty()) spec += ", "; spec += nm[i - 11]; }
    std::string s = ac == 0 ? "every class may access" : "barred:";
    if (!ord.empty()) s += " ordinary classes " + ord + (ord.size() == 19 ? " (all ordinary subscribers)" : "");
    if ((ac >> 10) & 1) s += " emergency calls";
    if (!spec.empty()) s += " " + spec;
    if (priority) s += "; priority access is on";
    return s;
}

// everything in the Investigate view as plain text, for the clipboard
std::string investigateText(const dect2::ThurayaTelemetry& t) {
    std::string s;
    char b[400];
    s += "OnAir SDR Thuraya investigate report\n";
    snprintf(b, sizeof b, "dial %.6f MHz, %.3f Msps, %.0f s, receiver error %.0f Hz\n", t.dialMhz, t.inputRate / 1e6, t.timeSec, t.cfoHz); s += b;
    s += "\nSatellites and beams:\n";
    for (const auto& bm : t.beams) {
        const auto& si = bm.si;
        if (!si.has3A) { snprintf(b, sizeof b, "  carrier %d: no segment 3A yet\n", bm.arfcn); s += b; continue; }
        snprintf(b, sizeof b, "  carrier %d: satellite %d (system %d) at %.2f N %.1f E radius %.1f km; beam centre %.1f %.1f; network %03d-%02d LAC %d (MSC %d, beam %d)\n",
                 bm.arfcn, si.satId, si.systemId, si.satLat, si.satLonEast, si.satRadiusKm, si.beamLat, si.beamLonEast, si.mcc, si.mnc, si.lac, si.lac >> 10, si.lac & 0x3FF);
        s += b;
        if (si.has1A) { snprintf(b, sizeof b, "    access: %s (classes 0x%04X)\n", accessText(si.accessClasses, si.cellBarred, si.priorityAccess).c_str(), si.accessClasses); s += b; }
        if (si.has3I) {
            snprintf(b, sizeof b, "    position reporting %s; update every %d min or %d km; position age %d min (paging %d min)\n", reportingName(si.positionReporting),
                     si.gpsUpdateTimerMin, si.gpsUpdateDistKm, si.gpsPositionAgeMin, si.pageGpsPositionAgeMin);
            s += b;
        }
        for (const auto& c : si.concurrent) { snprintf(b, sizeof b, "    concurrent broadcast carrier %d: satellite %d, network %03d-%02d\n", c.arfcn, c.satId, c.mcc, c.mnc); s += b; }
    }
    for (const auto& tk : t.satTracks) {
        float lo = 1e9f, hi = -1e9f;
        for (const auto& [ts, hz] : tk.cfo) { lo = std::min(lo, hz); hi = std::max(hi, hz); }
        snprintf(b, sizeof b, "  satellite %d over %.1f h: %.2f..%.2f N, %.2f..%.2f E, radius %.0f..%.0f km, frequency swing %.0f Hz (%zu points)\n", tk.satId,
                 (tk.lastSec - tk.firstSec) / 3600, tk.latMin, tk.latMax, tk.lonMin, tk.lonMax, tk.radMin, tk.radMax, tk.cfo.empty() ? 0.0 : hi - lo, tk.cfo.size());
        s += b;
    }
    s += "\nAccess refusals by cause:\n";
    for (const auto& [k, v] : t.rejectCauses) { snprintf(b, sizeof b, "  %s: %llu\n", k.c_str(), (unsigned long long)v); s += b; }
    snprintf(b, sizeof b, "  positions accepted %llu, country/region names sent %llu (not shown), redirects %llu\n", (unsigned long long)t.positionAccepted,
             (unsigned long long)t.regionTexts, (unsigned long long)t.redirects);
    s += b;
    s += "\nSignals that are not GMR-1 carriers:\n";
    for (const auto& o : t.otherSignals) {
        snprintf(b, sizeof b, "  %.4f MHz, %.1f kHz, %.1f dB, seen %d scans (", o.freqMhz, o.widthKhz, o.snrDb, o.scans);
        s += b + o.fit + ")\n";
    }
    s += "\nGPS broadcast orbit against the almanac:\n";
    for (const auto& g : t.gpsChecks) { snprintf(b, sizeof b, "  PRN %d: %.1f km\n", g.prn, g.diffKm); s += b; }
    s += "\nActivity per minute (pages, terminals paged, assignments, refusals, busiest timeslots, alert bursts):\n";
    for (size_t i = 0; i + 1 < t.activity.size(); i++) {
        const auto& m = t.activity[i];
        snprintf(b, sizeof b, "  %.0f s: %u %u %u %u %d %u\n", m.startSec, m.pages, m.pagedTerminals, m.assignments, m.rejects, m.busySlots, m.alertBursts);
        s += b;
    }
    s += "\nBroadcast changes:\n";
    for (const auto& c : t.siChanges) {
        snprintf(b, sizeof b, "  %.0f s carrier %d segment %s: %s -> %s\n", c.sec, c.arfcn, c.segment.c_str(), c.before.c_str(), c.after.c_str());
        s += b;
    }
    s += "\nNot known to the decoder:\n";
    for (const auto& u : t.unknowns) {
        snprintf(b, sizeof b, "  %s: %llu (carrier %d)%s%s\n", u.what.c_str(), (unsigned long long)u.count, u.arfcn, u.rawHex.empty() ? "" : " raw ", u.rawHex.c_str());
        s += b;
    }
    return s;
}

void investigateView(const App& a, const dect2::ThurayaTelemetry& t) {
    ImGui::BeginChild("##thinv", ImVec2(0, 0));
    if (ImGui::Button(tr("Copy report"))) ImGui::SetClipboardText(investigateText(t).c_str());
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Copies everything on this page as text."));
    ImGui::SeparatorText(tr("Satellites"));
    if (t.beams.empty()) ImGui::TextDisabled("%s", tr("no broadcast carrier yet"));
    for (const auto& bm : t.beams) {
        const auto& si = bm.si;
        if (!si.has3A) continue;
        kvRow(a, "satellite", "%d (system %d) at %.1f E, %.2f N, radius %.1f km  [carrier %d]", si.satId, si.systemId, si.satLonEast, si.satLat, si.satRadiusKm, bm.arfcn);
        kvRow(a, "beam", "centre %s %s, location area %d (read as switching centre %d, spot beam %d: a community finding, not in the specification)",
              latText(si.beamLat).c_str(), lonText(si.beamLonEast).c_str(), si.lac, si.lac >> 10, si.lac & 0x3FF);
        if (si.has1A) kvRow(a, "access", "%s", accessText(si.accessClasses, si.cellBarred, si.priorityAccess).c_str());
        for (const auto& c : si.concurrent) kvRow(a, "also here", "broadcast carrier %d of satellite %d, network %03d-%02d", c.arfcn, c.satId, c.mcc, c.mnc);
    }
    // each satellite over the session: does it move?
    for (const auto& tk : t.satTracks) {
        const double hours = (tk.lastSec - tk.firstSec) / 3600;
        kvRow(a, "satellite moves", "%d: broadcast position %.2f to %.2f N, %.2f to %.2f E, radius %.0f to %.0f km over %.1f h", tk.satId, tk.latMin, tk.latMax,
              tk.lonMin, tk.lonMax, tk.radMin, tk.radMax, hours);
        if (tk.cfo.size() >= 2) {
            std::vector<float> v;
            float lo = 1e9f, hi = -1e9f;
            for (const auto& [ts, hz] : tk.cfo) { v.push_back(hz); lo = std::min(lo, hz); hi = std::max(hi, hz); }
            kvRow(a, "frequency", "%.0f Hz swing over %.1f h (the receiver's own drift included)", hi - lo, (tk.cfo.back().first - tk.cfo.front().first) / 3600);
            char id[32]; snprintf(id, sizeof id, "##thcfo%d", tk.satId);
            ImGui::PlotLines(id, v.data(), (int)v.size(), 0, nullptr, lo - 1, hi + 1, ImVec2(-1, 60));
        }
    }
    if (!t.satTracks.empty()) {
        ImGui::PushTextWrapPos(0);
        ImGui::TextDisabled("%s", tr("A satellite in an inclined orbit moves north and south once a day: its broadcast latitude changes, and its frequency swings "
                                     "with it (Thuraya-2, also at 44 E, is inclined about 8 to 9 degrees: about 170 Hz each way from the UAE, 300 Hz from northern Europe), unless the network "
                                     "takes the Doppler out. Thuraya-4 is new and should hardly move. Record for a few hours; with two satellites in the capture "
                                     "the receiver's own drift cancels between them."));
        ImGui::PopTextWrapPos();
    }
    ImGui::SeparatorText(tr("Position policy"));
    for (const auto& bm : t.beams) {
        const auto& si = bm.si;
        if (!si.has3I) continue;
        kvRow(a, "position reporting", "%s  [carrier %d]", tr(reportingName(si.positionReporting)), bm.arfcn);
        kvRow(a, "phones report", "every %d min or after %d km; a position older than %d min (%d min for a call to the phone) is measured again",
              si.gpsUpdateTimerMin, si.gpsUpdateDistKm, si.gpsPositionAgeMin, si.pageGpsPositionAgeMin);
    }
    if (t.rejectPosTimerMin >= 0) kvRow(a, "in rejects", "every %d min or after %d km", t.rejectPosTimerMin, t.rejectPosDistKm);
    if (t.rejectCauses.empty() && t.positionAccepted == 0) ImGui::TextDisabled("%s", tr("no refusal or position check yet"));
    for (const auto& [k, v] : t.rejectCauses) kvRow(a, "refused", "%llu x %s", (unsigned long long)v, k.c_str());
    if (t.positionAccepted || t.regionTexts || t.redirects)
        kvRow(a, "position checks", "%llu accepted, %llu country / region names sent (never shown), %llu redirects to another carrier",
              (unsigned long long)t.positionAccepted, (unsigned long long)t.regionTexts, (unsigned long long)t.redirects);
    ImGui::SeparatorText(tr("Signals that are not GMR-1 carriers"));
    if (t.otherSignals.empty()) ImGui::TextDisabled("%s", tr("none in the capture"));
    else if (ImGui::BeginTable("##thos", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_BordersInnerH)) {
        ImGui::TableSetupColumn("MHz"); ImGui::TableSetupColumn(tr("Width")); ImGui::TableSetupColumn(tr("Over floor")); ImGui::TableSetupColumn(tr("Seen"));
        ImGui::TableSetupColumn(tr("Fits"), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();
        for (const auto& o : t.otherSignals) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn(); ImGui::Text("%.4f", o.freqMhz);
            ImGui::TableNextColumn(); ImGui::Text("%.1f kHz", o.widthKhz);
            ImGui::TableNextColumn(); ImGui::Text("%.1f dB", o.snrDb);
            ImGui::TableNextColumn(); ImGui::Text("%.0f s", o.lastSec - o.firstSec);
            ImGui::TableNextColumn(); ImGui::PushTextWrapPos(0); ImGui::TextUnformatted(o.fit.c_str()); ImGui::PopTextWrapPos();   // a result, not help: wrapped in its cell
        }
        ImGui::EndTable();
    }
    ImGui::SeparatorText(tr("GPS check"));
    if (t.gpsChecks.empty()) ImGui::TextDisabled("%s", tr("needs the GPS broadcast channel and the almanac from the paging channel"));
    else if (ImGui::BeginTable("##thgc", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_BordersInnerH)) {
        ImGui::TableSetupColumn("PRN"); ImGui::TableSetupColumn(tr("Apart")); ImGui::TableSetupColumn(tr("Broadcast orbit against the almanac"), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();
        for (const auto& g : t.gpsChecks) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn(); ImGui::Text("%d", g.prn);
            ImGui::TableNextColumn(); ImGui::Text("%.1f km", g.diffKm);
            ImGui::TableNextColumn();
            if (g.diffKm < 20) ImGui::TextColored(pal::okGreen(), "%s", tr("agree"));
            else if (g.diffKm < 100) ImGui::TextColored(pal::warnAmber(), "%s", tr("loose (an old almanac?)"));
            else ImGui::TextColored(pal::badRed(), "%s", tr("disagree"));
        }
        ImGui::EndTable();
    }
    ImGui::SeparatorText(tr("Activity"));
    if (t.activity.size() < 2) ImGui::TextDisabled("%s", tr("counted minute by minute once a beam is decoded"));
    else {
        std::vector<float> pa, bs;
        float hi = 1, hb = 1;
        for (size_t i = 0; i + 1 < t.activity.size(); i++) {
            const auto& m = t.activity[i];
            pa.push_back((float)(m.pages + m.assignments)); bs.push_back((float)m.busySlots);
            hi = std::max(hi, pa.back()); hb = std::max(hb, bs.back());
        }
        const auto& last = t.activity[t.activity.size() - 2];
        kvRow(a, "last minute", "%u pages (%u terminals), %u assignments, %u refusals, up to %d timeslots busy, %u alert bursts", last.pages, last.pagedTerminals,
              last.assignments, last.rejects, last.busySlots, last.alertBursts);
        ImGui::PlotLines("##thact", pa.data(), (int)pa.size(), 0, tr("pages + assignments per minute"), 0, hi * 1.1f, ImVec2(-1, 60));
        ImGui::PlotHistogram("##thbusy", bs.data(), (int)bs.size(), 0, tr("busiest timeslots per minute"), 0, hb * 1.1f, ImVec2(-1, 40));
    }
    ImGui::SeparatorText(tr("Broadcast changes"));
    if (t.siChanges.empty()) ImGui::TextDisabled("%s", tr("none: every beam broadcasts what it did in its first minute"));
    else if (ImGui::BeginTable("##thsc", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_BordersInnerH)) {
        ImGui::TableSetupColumn(tr("At")); ImGui::TableSetupColumn(tr("Carrier")); ImGui::TableSetupColumn(tr("Segment"));
        ImGui::TableSetupColumn(tr("Before / after (bits, hex)"), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();
        for (auto it = t.siChanges.rbegin(); it != t.siChanges.rend(); ++it) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn(); ImGui::Text("%.0f s", it->sec);
            ImGui::TableNextColumn(); ImGui::Text("%d", it->arfcn);
            ImGui::TableNextColumn(); ImGui::TextUnformatted(it->segment.c_str());
            ImGui::TableNextColumn(); ImGui::PushFont(a.mono, 0); ImGui::Text("%s\n%s", it->before.c_str(), it->after.c_str()); ImGui::PopFont();
        }
        ImGui::EndTable();
    }
    ImGui::SeparatorText(tr("Not known to the decoder"));
    if (t.unknowns.empty()) ImGui::TextDisabled("%s", tr("nothing so far"));
    else if (ImGui::BeginTable("##thun", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_BordersInnerH)) {
        ImGui::TableSetupColumn(tr("What")); ImGui::TableSetupColumn(tr("Count")); ImGui::TableSetupColumn(tr("Carrier"));
        ImGui::TableSetupColumn(tr("Raw (broadcast only)"), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();
        for (const auto& u : t.unknowns) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn(); ImGui::TextUnformatted(u.what.c_str());
            ImGui::TableNextColumn(); ImGui::Text("%llu", (unsigned long long)u.count);
            ImGui::TableNextColumn(); ImGui::Text("%d", u.arfcn);
            ImGui::TableNextColumn(); ImGui::PushFont(a.mono, 0); ImGui::TextUnformatted(u.rawHex.empty() ? "-" : u.rawHex.c_str()); ImGui::PopFont();
        }
        ImGui::EndTable();
    }
    ImGui::Spacing();
    ImGui::PushTextWrapPos(0);
    ImGui::TextDisabled("%s", tr("Network measurements only: no phone's identity or position is shown. The country / region names the network sends to phones are counted, never shown."));
    ImGui::PopTextWrapPos();
    ImGui::EndChild();
}

void tab(App& a) {
    loadState();
    subNav("thv", S.view, {"Beams", "Carriers", "Events", "Cell broadcast", "Investigate"});
    if (!live(a)) { ImGui::TextDisabled("%s", a.engine.running() ? tr("starting") : tr("stopped")); return; }
    const dect2::ThurayaTelemetry& t = a.rx.thuraya;
    switch (S.view) {
    case 0: beamView(a, t); break;
    case 1: carrierView(t); break;
    case 2: eventView(a, t); break;
    case 3: cbView(a, t); break;
    default: investigateView(a, t); break;
    }
}

void list(App& a) {
    if (!live(a)) { ImGui::TextDisabled("%s", a.engine.running() ? tr("starting") : tr("stopped")); return; }
    const dect2::ThurayaTelemetry& t = a.rx.thuraya;
    if (ImGui::BeginTable("##thl", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit, ImVec2(0, ImGui::GetContentRegionAvail().y))) {
        ImGui::TableSetupColumn(tr("Carrier")); ImGui::TableSetupColumn(tr("Role"), ImGuiTableColumnFlags_WidthStretch); ImGui::TableSetupColumn("SNR");
        for (const auto& c : t.carriers) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::PushStyleColor(ImGuiCol_Text, c.locked ? pal::okGreen() : ImGui::GetStyleColorVec4(ImGuiCol_Text));
            ImGui::Text("%d", c.arfcn);
            ImGui::PopStyleColor();
            ImGui::TableNextColumn();
            if (c.activeSlots > 0) ImGui::Text("%s, %d busy", tr(roleName(c.role)), c.activeSlots); else ImGui::TextUnformatted(tr(roleName(c.role)));
            ImGui::TableNextColumn(); ImGui::Text("%.0f", c.snrDb);
        }
        ImGui::EndTable();
    }
    if (t.carriers.empty()) ImGui::TextDisabled("%s", tr("no carrier yet"));
}

void constellation(const dect2::ThurayaTelemetry& t) {
    const float sz = std::min(220 * gUi, ImGui::GetContentRegionAvail().x);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, ImVec2(p.x + sz, p.y + sz), ImGui::GetColorU32(ImGuiCol_FrameBg));
    const ImVec2 c(p.x + sz / 2, p.y + sz / 2);
    dl->AddLine(ImVec2(p.x, c.y), ImVec2(p.x + sz, c.y), ImGui::GetColorU32(ImGuiCol_Border));
    dl->AddLine(ImVec2(c.x, p.y), ImVec2(c.x, p.y + sz), ImGui::GetColorU32(ImGuiCol_Border));
    const float s = sz * 0.3f;
    for (const auto& v : t.symbols) {
        const float x = std::clamp(v.real(), -1.6f, 1.6f), y = std::clamp(v.imag(), -1.6f, 1.6f);
        dl->AddCircleFilled(ImVec2(c.x + x * s, c.y - y * s), 1.6f * gUi, ImGui::GetColorU32(pal::accent(0.8f)));
    }
    ImGui::Dummy(ImVec2(sz, sz));
}

void receiver(App& a) {
    if (!live(a)) { ImGui::TextDisabled("%s", a.engine.running() ? tr("starting") : tr("stopped")); return; }
    const dect2::ThurayaTelemetry& t = a.rx.thuraya;
    kvRow(a, "state", "%s", dect2::thurayaSummary(t).c_str());
    kvRow(a, "carriers", "%d active of %d on the grid, %zu watched", t.carriersActive, t.carriersSeen, t.carriers.size());
    if (t.state >= 2) kvRow(a, "frequency error", "%.0f Hz (%.2f ppm)", t.cfoHz, t.ppm);
    kvRow(a, "broadcast blocks", "%llu system information (%llu by combining repeats), FCCH %llu", (unsigned long long)t.bcchBlocks,
          (unsigned long long)t.bcchCombined, (unsigned long long)t.fcchBursts);
    if (t.gbchBlocks > 0) kvRow(a, "GPS broadcast", "%llu blocks (%llu by combining repeats)", (unsigned long long)t.gbchBlocks, (unsigned long long)t.gbchCombined);
    kvRow(a, "paging / access", "%llu pages (%llu terminals), %llu assignments, %llu rejects (%llu by combining)", (unsigned long long)t.pages,
          (unsigned long long)t.pagedTerminals, (unsigned long long)t.assignments, (unsigned long long)t.rejects, (unsigned long long)t.dc6Combined);
    if (t.alertBursts > 0) kvRow(a, "alerts (BACH)", "%llu bursts, about %llu alerts (15 bursts each; who they are for is not read)", (unsigned long long)t.alertBursts,
                                 (unsigned long long)(t.alertBursts / 15));
    kvRow(a, "traffic", "%d busy channels; %llu voice and %llu data bursts", t.activeCalls, (unsigned long long)t.voiceBursts, (unsigned long long)t.dataBursts);
    kvRow(a, "signalling", "%llu blocks in the clear, %llu ciphered (not decoded)", (unsigned long long)t.clearSignalling, (unsigned long long)t.cipheredBlocks);
    kvRow(a, "blocks", "%llu passed the CRC, %llu failed", (unsigned long long)t.blocksOk, (unsigned long long)t.blocksBad);
    kvRow(a, "signal", "%.1f dB (broadcast carrier, Es/N0), level %.1f dB", t.snrDb, t.levelDb);
    kvRow(a, "input", "%.3f Msps", t.inputRate / 1e6);
    ImGui::Spacing();
    constellation(t);
    ImGui::Spacing();
    ImGui::PushTextWrapPos(0);
    ImGui::TextDisabled("%s", tr("Receive only. Thuraya GMR-1 downlink: 31.25 kHz carriers, pi/4 QPSK at 23.4 ksym/s. Shown: what the network broadcasts to every terminal in the beam, and signalling that was sent in the clear. Never shown: voice, short messages, phone or subscriber identities. Ciphered blocks are counted, not decoded."));
    ImGui::PopTextWrapPos();
}

void decoder(App& a, bool&) {
    loadState();
    ImGui::SetNextItemWidth(120 * gUi);
    if (ImGui::SliderInt(tr("carriers at once"), &S.maxCarriers, 1, 64)) {
        plat::prefs().setI("thurayaMaxCarriers", S.maxCarriers); plat::prefs().flush();
        a.engine.thuraya().setMaxCarriers(S.maxCarriers);
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("How many 31.25 kHz carriers of the capture are demodulated at once (the strongest first). More costs CPU."));
    flowNext();
    if (resultsClearButton("thuraya")) a.engine.thuraya().clearResults();
    const auto plan = sweepPlan(a.tune.sampleRate);
    if (ImGui::Checkbox(tr("Sweep the band"), &S.sweep)) { S.sweepStep = 0; S.sweepAt = 0; }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", tr("Steps the radio across the whole Thuraya downlink band, 1525 - 1559 MHz, and stays on each part a while: every "
                                   "carrier and unknown signal there is found and measured. The events keep what was found."));
    if (S.sweep) {
        flowNext();
        ImGui::SetNextItemWidth(110 * gUi);
        ImGui::SliderInt(tr("seconds each"), &S.sweepDwell, 20, 300);
        ImGui::TextDisabled(tr("part %d of %zu: %.1f MHz (%.1f MHz wide each)"), S.sweepStep % (int)std::max<size_t>(plan.size(), 1) + 1, plan.size(),
                            plan.empty() ? 0.0 : plan[(size_t)S.sweepStep % plan.size()] / 1e6, 0.8 * a.tune.sampleRate / 1e6);
    }
}

void synth(App& a, bool& changed) {
    SynthConfig& sc = a.tune.synth;
    ImGui::TextDisabled("%s", tr("a made-up spot beam around 1540 MHz: broadcast carrier, paging, cell broadcast, calls and signalling"));
    const char* items[] = {"Whole beam", "Broadcast carrier only", "Noise only"};
    int v = std::clamp(sc.modeOpt[0], 0, 2);
    ImGui::SetNextItemWidth(200 * gUi);
    if (ImGui::Combo("##thsyn", &v, items, 3)) { sc.modeOpt[0] = v; changed = true; }
    // the other systems the Investigate page looks for, each beside the beam
    bool nb = sc.modeOpt[4] != 0, nr = sc.modeOpt[5] != 0, unk = sc.modeOpt[6] != 0, bach = sc.modeOpt[7] != 0, pkt = sc.modeOpt[8] != 0;
    if (ImGui::Checkbox(tr("an NB-NTN cell"), &nb)) { sc.modeOpt[4] = nb ? 1 : 0; changed = true; }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("A 3GPP narrowband cell (as Skylo uses on Thuraya-4) 625 kHz above 1540 MHz; needs 2 Msps or more."));
    flowNext();
    if (ImGui::Checkbox(tr("a 5G NR cell"), &nr)) { sc.modeOpt[5] = nr ? 1 : 0; changed = true; }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("A 5G cell 3.84 MHz wide at 1542.25 MHz (as NR-NTN would be); needs 10 Msps."));
    flowNext();
    if (ImGui::Checkbox(tr("an unknown carrier"), &unk)) { sc.modeOpt[6] = unk ? 1 : 0; changed = true; }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("A QPSK carrier at 36 ksymbol/s off the channel grid, for the blind measurement."));
    flowNext();
    if (ImGui::Checkbox(tr("alert bursts"), &bach)) { sc.modeOpt[7] = bach ? 1 : 0; changed = true; }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("BACH alert bursts on the broadcast carrier: one alert (15 bursts) every 5 s."));
    flowNext();
    if (ImGui::Checkbox(tr("a packet carrier"), &pkt)) { sc.modeOpt[8] = pkt ? 1 : 0; changed = true; }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("16APSK packet bursts on a carrier of the grid at 1539.5625 MHz (as GMR-1 3G sends), for the blind measurement."));
}

void status(App& a) {
    const bool run = a.engine.running(), on = live(a);
    const SignalStats& st = a.spec.stats;
    const AdcStatus adc = classifyAdc(st.rmsDbfs, st.peak, st.clipFraction);
    lamp("IQ", run ? (adc == AdcStatus::Overload ? 3 : (adc == AdcStatus::Good ? 1 : 2)) : 0, (int)Ic::Wave); flowNext(12 * gUi);
    lamp(tr("Frame lock"), !on ? 0 : a.rx.thuraya.state >= 2 ? 1 : a.rx.thuraya.state == 1 ? 2 : 0); flowNext(10 * gUi);
    lamp(tr("System info"), !on ? 0 : a.rx.thuraya.state >= 3 ? 1 : 0); flowNext(10 * gUi);
    ImGui::TextDisabled("|"); flowNext(10 * gUi);
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", tr("State")); ImGui::SameLine(0, 5 * gUi);
    ImGui::PushFont(a.mono, 0); ImGui::TextUnformatted(!on ? (run ? tr("starting") : tr("stopped")) : dect2::thurayaSummary(a.rx.thuraya).c_str()); ImGui::PopFont();
}

void summary(const App& a, std::string& l1, std::string& l2) {
    l1 = "Thuraya";
    if (live(a)) l2 = dect2::thurayaSummary(a.rx.thuraya);
}

void tick(App& a) {
    loadState();
    static int pushed = -1;
    if (pushed != S.maxCarriers) { pushed = S.maxCarriers; a.engine.thuraya().setMaxCarriers(S.maxCarriers); }
    // the band sweep (a radio only)
    if (S.sweep && a.engine.running() && a.devices[a.devIdx].isRadio()) {
        const auto plan = sweepPlan(a.tune.sampleRate);
        const double t = ImGui::GetTime();
        if (S.sweepAt == 0 || t - S.sweepAt >= S.sweepDwell) {
            if (S.sweepAt != 0) S.sweepStep = (S.sweepStep + 1) % (int)plan.size();
            S.sweepAt = t;
            const double f = plan[(size_t)S.sweepStep % plan.size()];
            if (std::fabs(a.tune.centerHz - f) > 1) {
                a.freqMhz = f / 1e6;
                a.tune.centerHz = f;
                a.engine.retune(a.tune);
            }
        }
    }
}

} // namespace

extern const ModeUi kThurayaUi;
const ModeUi kThurayaUi = {
    .sideTitle = "CARRIERS",
    .tabName = "Beams",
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
