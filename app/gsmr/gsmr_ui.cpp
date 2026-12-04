// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// GSM-R screens: the base station table (ARFCN, BSIC, operator code, location area, cell identity, level, last seen), the channel lists
// of System Information 1 and 2, the carriers seen in the spectrum, a band scan for radios that cannot take the whole railway band at
// once, and the log. Only what base stations broadcast to every mobile is shown.
#include "app.h"
#include "../d40/d40_ui.h"
#include "state/results_export.h"
#include "dect2/gsmr/gsmr_cbch.h"
#include "dect2/gsmr/gsmr_rx.h"
#include "dect2/gsmr/gsmr_si.h"
#include "dect2/gsmr/gsmr_tel.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <string>
#include <vector>

namespace {

struct State {
    int view = 0;                 // 0 cells, 1 channel lists, 2 carriers, 3 log
    int sel = -1;                 // selected cell (index in cells)
    bool railway = true, publicBand = false, dcsBand = false;
    bool scanning = false;
    std::vector<double> plan;     // centres, MHz
    size_t step = 0;
    double stepAt = 0;
    float dwell = 7.0f;           // a capture is 2.2 s, and the search takes about as long again
};
State S;

bool live(const App& a) { return a.rx.standard == 40; }

std::string ago(int64_t t) {
    if (t <= 0) return "-";
    const long d = (long)(std::time(nullptr) - t);
    char b[32];
    if (d < 60) snprintf(b, sizeof b, "%ld s", std::max(0L, d)); else if (d < 3600) snprintf(b, sizeof b, "%ld min", d / 60); else snprintf(b, sizeof b, "%ld h", d / 3600);
    return b;
}

std::string opText(const dect2::GsmrCell& c) {
    if (!c.hasLai) return "-";
    char b[96];
    snprintf(b, sizeof b, "%03d-%0*d", c.mcc, c.mncDigits, c.mnc);
    return c.op.empty() ? std::string(b) : std::string(b) + " " + c.op;
}

std::string listText(const std::vector<int>& v) {
    std::string s;
    for (int n : v) s += std::to_string(n) + " ";
    return s.empty() ? "-" : s;
}

void makePlan(const App& a) {
    S.plan.clear();
    const double span = std::max(1.0, a.tune.sampleRate / 1e6 * 0.75);   // the part of the sample band searched whole
    auto add = [&](double lo, double hi) { for (double c = lo + span / 2; c - span / 2 < hi; c += span) S.plan.push_back(std::round(c * 10) / 10); };
    if (S.railway) add(921.0, 925.0);
    if (S.publicBand) add(925.0, 960.0);
    if (S.dcsBand) add(1805.0, 1880.0);
}

void scanBar(App& a) {
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("Bands");
    flowNext(6 * gUi);
    ImGui::Checkbox("GSM-R 921 - 925##gb0", &S.railway);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("The railway allocation: ARFCN 955 - 973, 921.2 - 924.8 MHz");
    flowNext(6 * gUi);
    ImGui::Checkbox("GSM 900 925 - 960##gb1", &S.publicBand);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("The public GSM 900 downlink: the same broadcast, the same decoder");
    flowNext(6 * gUi);
    ImGui::Checkbox("DCS 1800 1805 - 1880##gb2", &S.dcsBand);
    flowNext(10 * gUi);
    if (!S.scanning) {
        if (runningButton(a, tr("Scan"), true)) { makePlan(a); S.step = 0; S.stepAt = 0; S.scanning = !S.plan.empty(); }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Step the radio over the chosen bands; every carrier in each step is searched. Receive only.");
    } else {
        if (ImGui::SmallButton("Stop scan")) S.scanning = false;
        ImGui::SameLine(); ImGui::TextDisabled("%zu / %zu", S.step + 1, S.plan.size());
    }
    flowNext(10 * gUi);
    if (ImGui::SmallButton("Clear")) a.engine.gsmr().clearCells();
    flowNext(10 * gUi);
    {
        static std::string note;
        resexp::Table t; t.cols = {"time", "frequency_hz", "mode", "operator", "arfcn", "bsic", "lac", "cell_id", "band", "level_db", "snr_db"};
        const std::string now = resexp::stamp();
        for (const auto& c : a.rx.gsmr.cells)
            t.add({now, resexp::num(c.freqHz, 0), c.railway ? "GSM-R" : c.freqHz > 1.7e9 ? "DCS 1800" : "GSM 900", opText(c), c.arfcn >= 0 ? std::to_string(c.arfcn) : "", std::to_string(c.ncc) + "-" + std::to_string(c.bcc),
                   c.hasLai ? std::to_string(c.lac) : "", c.hasSi3 ? std::to_string(c.cellId) : "", c.railway ? "GSM-R" : c.freqHz > 1.7e9 ? "DCS 1800" : "GSM 900",
                   resexp::num(c.levelDb, 0), resexp::num(c.snrDb, 0)});
        resexp::saveButton(t, "gsmr", note, "svgsmr");
        if (!note.empty()) { ImGui::SameLine(); ImGui::TextDisabled("%s", note.c_str()); }
    }
    flowEnd();
}

void cellTable(App& a) {
    const dect2::GsmrTelemetry& t = a.rx.gsmr;
    const bool wide = ImGui::GetContentRegionAvail().x > 900 * gUi;
    const int nc = wide ? 10 : 6;
    const ImGuiTableFlags fl = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_BordersInnerV;
    if (!ImGui::BeginTable("##gcells", nc, fl, ImVec2(0, ImGui::GetContentRegionAvail().y))) return;
    ImGui::TableSetupScrollFreeze(0, 1);
    if (wide) for (const char* h : {"Operator", "ARFCN", "MHz", "BSIC", "LAC", "Cell", "Band", "Level", "SNR", "Seen"}) ImGui::TableSetupColumn(h);
    else for (const char* h : {"Operator", "ARFCN", "BSIC", "LAC", "Cell", "Level"}) ImGui::TableSetupColumn(h);
    ImGui::TableHeadersRow();
    for (size_t i = 0; i < t.cells.size(); i++) {
        const auto& c = t.cells[i];
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        char l[128]; snprintf(l, sizeof l, "%s##g%zu", opText(c).c_str(), i);
        if (ImGui::Selectable(l, S.sel == (int)i, ImGuiSelectableFlags_SpanAllColumns)) S.sel = (int)i;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s, %.1f MHz, BSIC %d-%d, offset %+.1f kHz, seen %s ago", opText(c).c_str(), c.freqHz / 1e6, c.ncc, c.bcc, c.cfoHz / 1e3, ago(c.lastWall).c_str());
        ImGui::TableNextColumn(); if (c.arfcn >= 0) ImGui::Text("%d", c.arfcn); else ImGui::TextDisabled("-");
        if (wide) { ImGui::TableNextColumn(); ImGui::Text("%.1f", c.freqHz / 1e6); }
        ImGui::TableNextColumn(); ImGui::Text("%d-%d", c.ncc, c.bcc);
        ImGui::TableNextColumn(); if (c.hasLai) ImGui::Text("%u", c.lac); else ImGui::TextDisabled("-");
        ImGui::TableNextColumn(); if (c.hasSi3) ImGui::Text("%u", c.cellId); else ImGui::TextDisabled("-");
        if (wide) { ImGui::TableNextColumn(); ImGui::TextUnformatted(c.railway ? "GSM-R" : c.freqHz > 1.7e9 ? "DCS 1800" : "GSM 900"); }
        ImGui::TableNextColumn(); ImGui::Text("%.0f", c.levelDb);
        if (wide) { ImGui::TableNextColumn(); ImGui::Text("%.0f", c.snrDb); }
        if (wide) { ImGui::TableNextColumn(); ImGui::TextUnformatted(ago(c.lastWall).c_str()); }
    }
    ImGui::EndTable();
}

// the 23 octets of a frame as hex, 8 per group: for the system information whose contents are not decoded
std::string frameHex(const dect2::gsmr::Frame23& f) {
    std::string s; char b[4];
    for (size_t i = 0; i < f.size(); i++) { snprintf(b, sizeof b, i ? " %02X" : "%02X", f[i]); s += b; if (i == 7 || i == 15) s += " "; }
    return s;
}

void detail(App& a) {
    ImGui::PushTextWrapPos(0);
    struct Pop { ~Pop() { ImGui::PopTextWrapPos(); } } pop_;
    const dect2::GsmrTelemetry& t = a.rx.gsmr;
    if (S.sel < 0 || S.sel >= (int)t.cells.size()) { ImGui::TextDisabled("select a base station"); return; }
    const auto& c = t.cells[(size_t)S.sel];
    ImGui::Text("ARFCN %d (%.1f MHz)%s, BSIC NCC %d BCC %d, frame number %d", c.arfcn, c.freqHz / 1e6, c.railway ? ", GSM-R band" : "", c.ncc, c.bcc, c.fn);
    ImGui::Text("level %.1f dBFS, SNR %.1f dB, offset %+.0f Hz, %llu SI messages, %llu failed", c.levelDb, c.snrDb, c.cfoHz, (unsigned long long)c.siMsgs, (unsigned long long)c.siBad);
    if (c.hasLai) ImGui::Text("Location area: %s (%s), LAC %u (0x%04X)", opText(c).c_str(), dect2::gsmrCountry(c.mcc), c.lac, c.lac);
    if (c.hasSi3) {
        ImGui::Text("SI3: cell identity %u, IMSI attach %s, CCCH-CONF %d, AG blocks reserved %d, paging multiframes %d, T3212 %d min",
                    c.cellId, c.attach ? "allowed" : "not allowed", c.ccchConf, c.agBlks, c.pagMfrms, c.t3212 * 6);
        ImGui::Text("radio link timeout %d SACCH blocks, DTX %d, reselect hysteresis %d dB, access level min %d dBm, max TX power level %d%s%s",
                    (c.rlTimeout + 1) * 4, c.dtx, c.reselHystDb, c.rxLevAccessMin - 110, c.msTxPwrMax, c.cellBar ? ", cell barred" : "", c.acBarred ? ", some access classes barred" : "");
    }
    if (c.hasLai) ImGui::Text(tr("Access flags: ACS %s, NECI %s"), c.acs ? tr("set") : tr("not set"), c.neci ? tr("set") : tr("not set"));
    if (c.cellRest.present)
        ImGui::Text(tr("Cell reselection: CBQ %s, reselect offset %d dB, temporary offset %d dB, penalty time code %d"), c.cellRest.cbq ? tr("set") : tr("not set"),
                    c.cellRest.reselOffset * 2, c.cellRest.tempOffset * 10, c.cellRest.penaltyTime);
    {
        const auto& e = c.ext;
        const auto& r3 = e.hasSi3 ? e.si3 : e.si4;
        if (e.hasSi3 || e.hasSi4)
            ImGui::Text(tr("GPRS / EDGE: %s%s"), r3.gprs ? tr("yes") : tr("no"), r3.gprs ? (std::string(", RA colour ") + std::to_string(r3.raColour)).c_str() : "");
        if (e.gprsOpts.present)
            ImGui::Text(tr("GPRS: network mode of operation %d, T3168 code %d, T3192 code %d, DRX timer max %d, BS_CV_MAX %d"), e.gprsOpts.nmo + 1, e.gprsOpts.t3168, e.gprsOpts.t3192, e.gprsOpts.drxTimerMax, e.gprsOpts.bsCvMax);
        if (e.si2ter.hasFdd) ImGui::Text(tr("3G neighbour (SI2ter): UARFCN %d"), e.si2ter.fddUarfcn);
        if (e.cbch.hasChannel) ImGui::Text(tr("Cell broadcast channel (SI4): type %d, timeslot %d, TSC %d, %s"), e.cbch.chanType, e.cbch.tn, e.cbch.tsc, e.cbch.hopping ? tr("hopping") : (std::string("ARFCN ") + std::to_string(e.cbch.arfcn)).c_str());
        char hh[64]; snprintf(hh, sizeof hh, "%s##si_ext%d_%d", tr("More cell parameters"), c.arfcn, c.bsic);
        if ((e.hasSi3 || e.hasSi4 || e.si2ter.present || e.si2q.present || e.gprsPower.present || e.hasSi9 || e.hasSi21) && ImGui::TreeNode(hh)) {
            if (e.hasSi3) {
                ImGui::Text(tr("SI3: power offset %s, early classmark %s, SI2quater on %s BCCH, SI13 on %s BCCH"), e.si3.hasPowerOffset ? std::to_string(e.si3.powerOffset).c_str() : "-",
                            e.si3.earlyClassmark ? tr("yes") : tr("no"), e.si3.si2qOnExt ? "extended" : "normal", e.si3.si13OnExt ? "extended" : "normal");
            }
            if (e.hasSi4 && e.si4.hasCbq3) ImGui::Text(tr("SI4: CBQ3 %d"), e.si4.cbq3);
            if (e.si2ter.present) ImGui::Text(tr("SI2ter: index %d of %d, 3G change mark %d, Qsearch_I code %d"), e.si2ter.index, e.si2ter.count, e.si2ter.threeGChangeMark, e.si2ter.qsearchI);
            if (e.si2q.present) ImGui::Text(tr("SI2quater: index %d of %d, BA_IND %d, 3G_BA_IND %d"), e.si2q.index, e.si2q.count, e.si2q.baInd, e.si2q.threeGBaInd);
            if (e.hasSi9) {
                static const int kRetrans[4] = {1, 2, 4, 7};
                ImGui::Text(tr("SI9 RACH control: max %d retransmissions, tx-integer code %d, %s, access classes barred: 0x%04X"), kRetrans[e.si9Info.maxRetrans & 3], e.si9Info.txInteger,
                            e.si9Info.cellBarAccess ? tr("cell access barred") : tr("cell access open"), (unsigned)e.si9Info.acBarred);
                std::string h; char hb[4];
                for (size_t i = 6; i < e.si9.size(); i++) { snprintf(hb, sizeof hb, i > 6 ? " %02X" : "%02X", e.si9[i]); h += hb; }
                ImGui::TextDisabled(tr("SI9 rest octets (not decoded): %s"), h.c_str());
            }
            if (e.hasSi21 && e.si21Rest.present) {
                ImGui::Text(tr("SI21: change mark %d, index %d of %d"), e.si21Rest.changeMark, e.si21Rest.index, e.si21Rest.count);
                if (e.si21Rest.hasEab) ImGui::Text(tr("Extended access barring: classes 0 - 9 barred mask 0x%03X, subcategory %d"), e.si21Rest.eabMask, e.si21Rest.eabSubcategory);
            }
            if (e.gprsPower.present) ImGui::Text(tr("GPRS power control: alpha code %d, T_AVG_W %d, T_AVG_T %d, N_AVG_I %d"), e.gprsPower.alpha, e.gprsPower.tAvgW, e.gprsPower.tAvgT, e.gprsPower.nAvgI);
            ImGui::TreePop();
        }
    }
    {   // 3G / 4G neighbours from SI2quater: collapsed by default
        int n3 = 0, n4 = 0;
        for (const auto& q : c.ext.si2qParts) { n3 += (int)q.threeG.size(); n4 += (int)q.eutran.size(); }
        if (n3 + n4 > 0) {
            char nh[96]; snprintf(nh, sizeof nh, "%s (%d 3G, %d 4G)##si2q%d_%d", tr("3G / 4G neighbours"), n3, n4, c.arfcn, c.bsic);
            if (ImGui::TreeNode(nh)) {
                for (const auto& q : c.ext.si2qParts) {
                    for (const auto& f : q.threeG) {
                        std::string cells;
                        for (const auto& cl : f.cells) {
                            cells += (cells.empty() ? "" : ", ") + std::to_string(cl.code) + (cl.diversity ? "d" : "");
                            if (cells.size() > 400) { cells += " ..."; break; }
                        }
                        ImGui::Text(f.tdd ? tr("3G TDD UARFCN %d: cell parameters %s") : tr("3G FDD UARFCN %d: scrambling codes %s"), f.uarfcn, cells.empty() ? "-" : cells.c_str());
                    }
                    for (const auto& g : q.eutran) {
                        std::string fr;
                        for (const auto& f : g.freqs) fr += (fr.empty() ? "" : ", ") + std::to_string(f.earfcn);
                        ImGui::Text(tr("4G EARFCN %s%s"), fr.c_str(), g.hasPriority ? (std::string(", priority ") + std::to_string(g.priority)).c_str() : "");
                    }
                }
                ImGui::TextDisabled("%s", tr("d: diversity. Only broadcast neighbour lists; nothing about users."));
                ImGui::TreePop();
            }
        }
    }
    const dect2::gsmr::Frame23* si13 = nullptr;
    for (const auto& r : c.rawSi) if (r.type == dect2::gsmr::kSi13) si13 = &r.frame;
    if (c.hasSi13 && si13) {
        if (c.si13.decoded) {
            ImGui::Text(tr("SI13: BCCH change mark %d, SI change field %d, RAC %d, SPGC CCCH support %s, priority access threshold %d, network control order %d"),
                        c.si13.bcchChangeMark, c.si13.siChangeField, c.si13.rac, c.si13.spgcCcchSup ? tr("set") : tr("not set"), c.si13.priorityAccessThr, c.si13.networkControlOrder);
            std::string h; char hb[4];
            for (size_t i = 6; i < si13->size(); i++) { snprintf(hb, sizeof hb, i > 6 ? " %02X" : "%02X", (*si13)[i]); h += hb; }
            ImGui::Text(tr("GPRS cell options (octets 7 - 23): %s"), h.c_str());
        } else {
            ImGui::TextDisabled("%s", tr("SI13: GPRS mobile allocation or PBCCH present, not decoded"));
        }
    }
    for (const auto& r : c.rawSi) {
        if (r.type == dect2::gsmr::kSi2quater || r.type == dect2::gsmr::kSi21 || r.type == dect2::gsmr::kSi9) continue;   // decoded above
        ImGui::TextDisabled("%s, %s", dect2::gsmr::siName(r.type), tr("contents not decoded, raw octets:"));
        ImGui::TextUnformatted(frameHex(r.frame).c_str());
    }
    std::string ty; for (int v : c.typesSeen) { ty += dect2::gsmr::siName(v); ty += " "; }
    ImGui::Text("messages read: %s", ty.empty() ? "-" : ty.c_str());
    if (std::find(c.typesSeen.begin(), c.typesSeen.end(), dect2::gsmr::kSi13) != c.typesSeen.end()) ImGui::TextUnformatted(tr("GPRS / EDGE: the cell sends SI13"));
    if (std::find(c.typesSeen.begin(), c.typesSeen.end(), dect2::gsmr::kSi2quater) != c.typesSeen.end()) ImGui::TextUnformatted(tr("3G / 4G neighbour information: the cell sends SI2quater"));
    if (const char* bn = dect2::gsmrBandName(c.freqHz); *bn) ImGui::Text(tr("Band: %s"), bn);
    if (c.ccch.blocks()) {
        const double n = (double)c.ccch.blocks();
        ImGui::Text(tr("CCCH load: %llu blocks, %.0f%% paging, %.0f%% assignments, %.0f%% rejects, %.0f%% idle (message kinds only, no contents read)"), (unsigned long long)c.ccch.blocks(),
                    100.0 * (double)c.ccch.paging / n, 100.0 * (double)c.ccch.assign / n, 100.0 * (double)c.ccch.reject / n, 100.0 * (double)c.ccch.idle / n);
    }
}

void listsView(App& a) {
    const dect2::GsmrTelemetry& t = a.rx.gsmr;
    if (!ImGui::BeginChild("##glists")) { ImGui::EndChild(); return; }
    bool any = false;
    for (const auto& c : t.cells) {
        if (!c.hasSi1 && !c.hasSi2 && !c.hasExtNeigh) continue;
        any = true;
        char h[96]; snprintf(h, sizeof h, "ARFCN %d %s##l%d_%d", c.arfcn, opText(c).c_str(), c.arfcn, c.bsic);
        if (!ImGui::TreeNode(h)) continue;
        if (c.hasSi1) {
            ImGui::Text("cell allocation (SI1): %s", listText(c.cellAlloc).c_str());
            ImGui::PushTextWrapPos(0); ImGui::TextDisabled("%s: %s", tr("downlink / uplink MHz (R = railway band)"), d40GsmrFrequencies(c.cellAlloc).c_str()); ImGui::PopTextWrapPos();   // 4.0 (app/d40)
        }
        if (c.hasSi2) {
            ImGui::Text("BCCH neighbours (SI2): %s", listText(c.neigh).c_str());
            ImGui::PushTextWrapPos(0); ImGui::TextDisabled("%s: %s", tr("downlink / uplink MHz (R = railway band)"), d40GsmrFrequencies(c.neigh).c_str()); ImGui::PopTextWrapPos();   // 4.0 (app/d40)
            ImGui::Text("neighbour NCC permitted: 0x%02X", c.nccPermitted);
        }
        if (c.hasExtNeigh) ImGui::Text("%s %s", tr("Extended neighbours: ARFCN list:"), listText(c.neighExt).c_str());
        if (!c.neighBis.empty()) ImGui::Text("%s %s", tr("more BCCH neighbours (SI2bis):"), listText(c.neighBis).c_str());
        ImGui::TreePop();
    }
    if (!any) ImGui::TextDisabled("no channel list read yet (SI1 / SI2)");
    ImGui::EndChild();
}

// Cell broadcast: the public SMSCB messages of combined BCCH + SDCCH/4 cells, newest first
void cbchView(App& a) {
    const dect2::GsmrTelemetry& t = a.rx.gsmr;
    struct Row { const dect2::GsmrCell* c; const dect2::gsmr::CbMessage* m; };
    std::vector<Row> rows;
    int combined = 0, other = 0;
    for (const auto& c : t.cells) {
        if (c.cbchCombined) combined++; else if (c.hasSi3) other++;
        for (const auto& m : c.cb.messages) rows.push_back({&c, &m});
    }
    std::stable_sort(rows.begin(), rows.end(), [](const Row& x, const Row& y) { return x.m->wall > y.m->wall; });
    ImGui::PushTextWrapPos(0);
    ImGui::TextDisabled("%s", tr("Cell broadcast: public messages (warnings, area information) that a cell sends to every mobile. They are readable only on a cell whose control channel is combined with its SDCCH/4; a cell broadcast channel on another timeslot cannot be read."));
    if (other) ImGui::TextDisabled(tr("%d cell(s) have no combined control channel here: their cell broadcast channel, if any, is on another timeslot and cannot be read."), other);
    if (!combined) ImGui::TextDisabled("%s", tr("No combined cell found yet."));
    ImGui::PopTextWrapPos();
    for (const auto& c : t.cells) if (c.cbchCombined)
        ImGui::TextDisabled(tr("ARFCN %d: %llu blocks, %llu idle, %llu messages"), c.arfcn, (unsigned long long)c.cb.blocks, (unsigned long long)c.cb.nulls, (unsigned long long)c.cb.messages.size());
    if (!ImGui::BeginChild("##gcb")) { ImGui::EndChild(); return; }
    for (const auto& r : rows) {
        const dect2::gsmr::CbMessage& m = *r.m;
        const dect2::gsmr::CbSerial sn = dect2::gsmr::splitSerial(m.serial);
        const char* cat = dect2::gsmr::cbCategory(m.msgId);
        ImGui::Text("ARFCN %d  id %u  %s  %s", r.c->arfcn, (unsigned)m.msgId, *cat ? cat : tr("other"), ago(m.wall).c_str());
        ImGui::TextDisabled(tr("serial: %s, message code %d, update %d, %d page(s), seen %d time(s)%s%s"), dect2::gsmr::cbScopeName(sn.scope), sn.code, sn.update, m.pages, m.count, m.lang.empty() ? "" : ", language ", m.lang.c_str());
        ImGui::PushTextWrapPos(0); ImGui::TextUnformatted(m.text.c_str()); ImGui::PopTextWrapPos();
        ImGui::Separator();
    }
    if (rows.empty()) ImGui::TextDisabled("%s", tr("no cell broadcast message received yet"));
    ImGui::EndChild();
}

void carrierView(App& a) {
    const dect2::GsmrTelemetry& t = a.rx.gsmr;
    if (t.carriers.empty()) { ImGui::TextDisabled("no carriers in the last block"); return; }
    for (const auto& c : t.carriers)
        ImGui::BulletText("%.2f MHz (ARFCN %d), %.0f dB over the floor, %s", c.freqHz / 1e6, dect2::gsmrHzToArfcn(c.freqHz), c.levelDb, c.synced ? "BCCH synchronised" : "no synchronisation");
}

void logView(App& a) {
    for (const auto& e : a.rx.gsmr.events) ImGui::TextUnformatted(e.text.c_str());
    if (a.rx.gsmr.events.empty()) ImGui::TextDisabled("nothing yet");
}

void tick(App& a) {
    if (!S.scanning) return;
    if (!a.engine.running()) { S.scanning = false; return; }
    const double now = ImGui::GetTime();
    if (S.stepAt == 0 || now - S.stepAt >= S.dwell) {
        if (S.stepAt != 0) S.step++;
        if (S.step >= S.plan.size()) { S.scanning = false; return; }
        tuneFreq(a, S.plan[S.step]);
        S.stepAt = now;
    }
}

void tab(App& a) {
    scanBar(a);
    ImGui::PushTextWrapPos(0);
    ImGui::TextDisabled("Receive only: the public information every GSM / GSM-R base station broadcasts to all mobiles (identity, operator code, location area). Nothing addressed to a mobile is decoded.");
    ImGui::PopTextWrapPos();
    subNav("gsmrv", S.view, {"Cells", "Channel lists", "Carriers", "Log", "Cell broadcast"});
    if (!live(a)) { ImGui::TextDisabled("%s", a.engine.running() ? "starting" : "start the receiver to find the railway cells around you"); return; }
    if (S.view == 0) {
        const float h = ImGui::GetContentRegionAvail().y;
        if (ImGui::BeginChild("##gct", ImVec2(0, h * 0.62f))) cellTable(a);
        ImGui::EndChild();
        detail(a);
    } else if (S.view == 1) listsView(a);
    else if (S.view == 2) carrierView(a);
    else if (S.view == 3) logView(a);
    else cbchView(a);
}

void list(App& a) {
    if (!live(a)) { ImGui::TextDisabled("%s", a.engine.running() ? "starting" : "stopped"); return; }
    for (const auto& c : a.rx.gsmr.cells) ImGui::Text("%4d %-12s %.0f", c.arfcn, opText(c).c_str(), c.levelDb);
    if (a.rx.gsmr.cells.empty()) ImGui::TextDisabled("none yet");
}

void receiver(App& a) {
    if (!live(a)) { ImGui::TextDisabled("%s", a.engine.running() ? "starting" : "stopped"); return; }
    const dect2::GsmrTelemetry& t = a.rx.gsmr;
    ImGui::Text("%s", dect2::gsmrSummary(t).c_str());
    ImGui::Text("%llu blocks searched, %llu SI messages, %llu failed", (unsigned long long)t.blocks, (unsigned long long)t.blocksOk, (unsigned long long)t.blocksBad);
    ImGui::Text("input %.2f Msps, %.1f dBFS", t.inputRate / 1e6, t.levelDb);
    if (t.inputRate < 3.5e6) ImGui::TextDisabled("%.1f MHz of the band at a time: use Scan for the rest", t.inputRate / 1e6 * 0.8);
}

void status(App& a) {
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("State"); ImGui::SameLine();
    ImGui::TextUnformatted(live(a) ? dect2::gsmrSummary(a.rx.gsmr).c_str() : (a.engine.running() ? "starting" : "stopped"));
}

void summary(const App& a, std::string& l1, std::string& l2) {
    l1 = "GSM-R";
    if (live(a)) l2 = dect2::gsmrSummary(a.rx.gsmr);
}

} // namespace

extern const ModeUi kGsmrUi;
const ModeUi kGsmrUi = {
    .sideTitle = "GSM-R",
    .tabName = "Cells",
    .tabIcon = Ic::Radio,
    .tab = tab,
    .receiver = receiver,
    .list = list,
    .status = status,
    .summary = summary,
    .tick = tick,
};
