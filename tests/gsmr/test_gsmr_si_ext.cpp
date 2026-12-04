// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// GSM / GSM-R: the rest octets of SI1, SI2ter, SI2quater, SI3, SI4 (with and without the CBCH elements), SI7 and SI13 read from hand-built
// frames. L / H bits are written against the 0x2B padding. No signal.
#include "dect2/gsmr/gsmr_si_ext.h"
using namespace dect2::gsmr;
#include "../common/test_util.h"

namespace {
struct W {
    Frame23 f; int pos;
    W(int octet, int type) : pos(octet * 8) { f.fill(0x2B); f[0] = 0x01; f[1] = 0x06; f[2] = (uint8_t)type; }
    void bit(int v) {
        const int pad = (0x2B >> (7 - (pos & 7))) & 1;
        (void)pad;
        if (v) f[(size_t)(pos >> 3)] |= (uint8_t)(0x80 >> (pos & 7)); else f[(size_t)(pos >> 3)] &= (uint8_t)~(0x80 >> (pos & 7));
        pos++;
    }
    void put(int v, int n) { for (int i = n - 1; i >= 0; i--) bit((v >> i) & 1); }
    void hl(bool h) { const int pad = (0x2B >> (7 - (pos & 7))) & 1; bit(h ? !pad : pad); }
};
}

int main() {
    // SI3 rest octets: selection params, power offset 2, SI2ter ind, early classmark, scheduling where 5, GPRS (RA colour 6, SI13 on ext),
    // 3G early, SI2quater ind (ext), SI21 ind (not ext)
    {
        W w(19, kSi3);
        w.hl(false);                           // (the four rest octets of SI3 leave no room for the selection parameters as well)
        w.hl(true); w.put(2, 2);
        w.hl(true); w.hl(true);
        w.hl(true); w.put(5, 3);
        w.hl(true); w.put(6, 3); w.bit(1);
        w.hl(false);
        w.hl(true); w.bit(1);
        w.hl(true); w.bit(0);
        RestFlags r = parseRestSi3(w.f.data());
        CHECK(!r.selParams, "SI3 selection params absent");
        CHECK(r.hasPowerOffset && r.powerOffset == 2, "SI3 power offset %d", r.powerOffset);
        CHECK(r.si2terInd && r.earlyClassmark && !r.threeGEarly, "SI3 si2ter / early classmark / 3G early");
        CHECK(r.hasScheduling && r.where == 5, "SI3 scheduling where %d", r.where);
        CHECK(r.gprs && r.raColour == 6 && r.si13OnExt, "SI3 GPRS indicator colour %d ext %d", r.raColour, r.si13OnExt);
        CHECK(r.hasSi2qPos && r.si2qOnExt, "SI3 SI2quater on ext");
        CHECK(!r.hasSi13altPos, "SI13alt position absent with GPRS");
        CHECK(r.hasSi21 && !r.si21OnExt, "SI3 SI21 indicator, normal BCCH");
        SiExt st; CHECK(applySiExt(w.f.data(), st) && st.hasSi3 && st.si3.raColour == 6, "SI3 into state");
    }
    // SI3 without GPRS: the SI13alt position bit is read
    {
        W w(19, kSi3);
        w.hl(false); w.hl(false); w.hl(false); w.hl(false); w.hl(false); w.hl(false); w.hl(false); w.hl(false);   // nothing present
        w.bit(1);                                                                                              // SI13alt on ext
        RestFlags r = parseRestSi3(w.f.data());
        CHECK(!r.gprs && r.hasSi13altPos && r.si13altOnExt && !r.hasSi21, "SI3 no GPRS: SI13alt on ext");
    }
    // SI1: NCH position 9, band indicator 1800
    {
        W w(19, kSi1);
        w.hl(true); w.put(9, 5); w.hl(true);
        RestFlags r = parseRestSi1(w.f.data());
        CHECK(r.nchPosition && r.nchPos == 9 && r.band1800, "SI1 NCH position %d band %d", r.nchPos, r.band1800);
    }
    // SI4 without the CBCH elements: rest octets at 13, GPRS (colour 3, normal), Rest Octets S with cell id 0xABCD and CBQ3 2
    {
        W w(13, kSi4);
        w.hl(true); w.bit(0); w.put(7, 6); w.put(1, 3); w.put(2, 5);
        w.hl(false);
        w.hl(true); w.put(3, 3); w.bit(0);
        w.hl(true);                           // Rest Octets S
        w.hl(false);                          // no LSA parameters
        w.hl(true); w.put(0xABCD, 16);
        w.hl(false);                          // no LSA ids
        w.hl(true); w.put(2, 2);
        Si4Cbch c = parseSi4Layout(w.f.data());
        CHECK(!c.hasChannel && !c.hasMa && c.restAt == 13, "SI4 without CBCH elements: rest at %d", c.restAt);
        RestFlags r = parseRestSi4(w.f.data(), c.restAt);
        CHECK(r.selParams && r.gprs && r.raColour == 3 && !r.si13OnExt && !r.hasPowerOffset, "SI4 rest flags");
        CHECK(r.hasCellId && r.cellId == 0xABCD && r.hasCbq3 && r.cbq3 == 2, "SI4 cell id %04X CBQ3 %d", r.cellId, r.cbq3);
        SiExt st; applySiExt(w.f.data(), st);
        CHECK(st.cellRest.present && st.cellRest.reselOffset == 7 && st.cellRest.tempOffset == 1 && st.cellRest.penaltyTime == 2, "SI4 cell rest");
    }
    // SI4 with the CBCH channel description (0x64: SDCCH/4 sub-channel 2 type code 3, TN 0, TSC 5, no hopping, ARFCN 600) and the mobile allocation (0x72, 2 octets)
    {
        W w(13, kSi4);
        w.f[13] = 0x64; w.f[14] = (uint8_t)((3 << 3) | 0); w.f[15] = (uint8_t)((5 << 5) | ((600 >> 8) & 3)); w.f[16] = (uint8_t)(600 & 0xFF);
        w.f[17] = 0x72; w.f[18] = 2; w.f[19] = 0x11; w.f[20] = 0x22;
        w.pos = 21 * 8;
        w.hl(true); w.bit(1); w.put(40, 6); w.put(3, 3); w.put(4, 5);
        Si4Cbch c = parseSi4Layout(w.f.data());
        CHECK(c.hasChannel && c.chanType == 3 && c.tn == 0 && c.tsc == 5 && !c.hopping && c.arfcn == 600, "CBCH channel: type %d tn %d tsc %d arfcn %d", c.chanType, c.tn, c.tsc, c.arfcn);
        CHECK(c.hasMa && c.ma.size() == 2 && c.ma[0] == 0x11 && c.ma[1] == 0x22, "CBCH mobile allocation");
        CHECK(c.restAt == 21, "rest octets start after the elements (%d)", c.restAt);
        SiExt st; applySiExt(w.f.data(), st);
        CHECK(st.cellRest.present && st.cellRest.cbq && st.cellRest.reselOffset == 40, "SI4 cell rest read after the CBCH elements");
    }
    // SI4 with only the CBCH channel description, hopping: MAIO 9, HSN 21
    {
        W w(13, kSi4);
        w.f[13] = 0x64; w.f[14] = (uint8_t)((1 << 3) | 2); w.f[15] = (uint8_t)((2 << 5) | 0x10 | (9 >> 2)); w.f[16] = (uint8_t)(((9 & 3) << 6) | 21);
        Si4Cbch c = parseSi4Layout(w.f.data());
        CHECK(c.hasChannel && c.hopping && c.maio == 9 && c.hsn == 21 && c.tn == 2 && c.tsc == 2 && !c.hasMa && c.restAt == 17, "hopping CBCH: maio %d hsn %d rest %d", c.maio, c.hsn, c.restAt);
    }
    // SI7 rest octets (the SI4 format from octet 3): cell id 0x1234
    {
        W w(3, kSi7);
        w.hl(false); w.hl(false); w.hl(false); w.hl(true); w.hl(false); w.hl(true); w.put(0x1234, 16);
        SiExt st; applySiExt(w.f.data(), st);
        CHECK(st.hasSi7 && st.si7.hasCellId && st.si7.cellId == 0x1234, "SI7 cell id");
    }
    // SI2ter: change mark, index 2 count 5, FDD UARFCN 10700 bandwidth 4, no TDD, no measurement parameters
    {
        W w(19, kSi2ter);
        w.hl(true); w.put(1, 1); w.put(0, 1); w.put(2, 3); w.put(5, 3);
        w.bit(1); w.put(0, 2); w.put(10700, 14); w.bit(1); w.put(4, 3);
        w.bit(0); w.bit(0);
        Si2terRest r = parseRestSi2ter(w.f.data());
        CHECK(r.present && r.mpChangeMark == 1 && r.index == 2 && r.count == 5, "SI2ter header");
        CHECK(r.hasFdd && r.fddUarfcn == 10700 && r.fddBw && r.fddBandwidth == 4 && !r.hasTdd && !r.hasMeas, "SI2ter FDD UARFCN %d", r.fddUarfcn);
    }
    // SI2ter with only the 3G measurement parameters (qsearch 3, FDD qoffset 6 qmin 2)
    {
        W w(19, kSi2ter);
        w.hl(true); w.put(0, 8); w.bit(0); w.bit(0);
        w.bit(1); w.put(3, 4); w.bit(1); w.put(6, 4); w.put(2, 3); w.bit(0);
        Si2terRest r = parseRestSi2ter(w.f.data());
        CHECK(!r.hasFdd && !r.hasTdd && r.hasMeas && r.qsearchI == 3 && r.hasFddPar && r.fddQoffset == 6 && r.fddQmin == 2 && !r.hasTddPar, "SI2ter 3G measurement parameters");
    }
    // SI2quater header: BA_IND 1, 3G_BA_IND 0, MP change mark 1, index 3 count 6, measurement parameters (report type 1, serving band 2)
    {
        W w(3, kSi2quater);
        w.put(1, 1); w.put(0, 1); w.put(1, 1); w.put(3, 4); w.put(6, 4); w.bit(1); w.put(1, 1); w.put(2, 2);
        Si2quaterRest r = parseRestSi2quater(w.f.data());
        CHECK(r.baInd == 1 && r.threeGBaInd == 0 && r.mpChangeMark == 1 && r.index == 3 && r.count == 6, "SI2quater header");
        CHECK(r.hasMeasParam && r.gsmReportType == 1 && r.servingBandReporting == 2, "SI2quater measurement parameters");
    }
    // SI2quater: the GPRS trees ahead of the 3G lists are walked (RTD6, BSIC, report priority, measurement parameters, NC, extension) and a
    // one cell FDD frequency is read behind them
    {
        W w(3, kSi2quater);
        w.put(1, 1); w.put(0, 1); w.put(1, 1); w.put(2, 4); w.put(5, 4);
        w.bit(0);                                                          // no measurement parameters
        w.bit(1); w.bit(1); w.bit(0); w.bit(0); w.put(12, 6); w.bit(1); w.bit(1); w.bit(0);   // RTD6: no start index, one RTD, last; RTD12 absent
        w.bit(1); w.bit(0); w.put(33, 6); w.put(2, 7); w.bit(0); w.put(1, 6); w.bit(1); w.put(2, 6);   // BSIC: no start, BSIC 33, two more
        w.bit(1); w.put(3, 7); w.put(5, 3);                                // report priority, 3 cells
        w.bit(1); w.put(5, 3); w.bit(1); w.put(2, 2); w.bit(0); w.put(1, 2); w.bit(1); w.put(40, 6); w.bit(0); w.bit(0); w.bit(0); w.bit(0);   // GPRS measurement parameters
        w.bit(1); w.put(2, 2); w.bit(1); w.put(0x155, 9);                  // NC measurement parameters
        w.bit(1); w.put(3, 8); w.put(0xA, 4);                              // extension information: 4 bits follow
        w.bit(1); w.bit(0); w.bit(0);                                      // 3G neighbour cells, no index start, no absolute index start
        w.bit(1); w.bit(0); w.bit(1); w.bit(0); w.put(10700, 14); w.bit(0); w.put(1, 5); w.put(321, 10); w.bit(0);   // FDD: one frequency, one cell (code 321)
        w.bit(0);                                                          // no TDD
        w.bit(0); w.bit(0);                                                // no 3G measurement parameters, no GPRS 3G parameters
        w.hl(false);                                                       // no Rel-5 additions
        CHECK(w.pos <= 23 * 8, "frame A fits: %d", w.pos);
        Si2quaterRest r = parseRestSi2quater(w.f.data());
        CHECK(r.index == 2 && r.count == 5 && r.baInd == 1 && r.mpChangeMark == 1, "SI2quater A header");
        CHECK(r.hasNc && r.ncOrder == 2, "SI2quater A NC order %d", r.ncOrder);
        CHECK(r.has3gNeighbours && !r.truncated && r.threeG.size() == 1, "SI2quater A one frequency (%zu, truncated %d)", r.threeG.size(), (int)r.truncated);
        if (!r.threeG.empty()) {
            const ThreeGFreq& f = r.threeG[0];
            CHECK(!f.tdd && f.uarfcn == 10700 && !f.hasBandwidth && !f.indic0 && f.cells.size() == 1, "SI2quater A frequency");
            if (f.cells.size() == 1) CHECK(f.cells[0].code == 321 && !f.cells[0].diversity, "SI2quater A cell code %d", f.cells[0].code);
        }
        CHECK(r.fddUarfcn.size() == 1 && r.fddUarfcn[0] == 10700 && r.tddUarfcn.empty() && r.eutran.empty(), "SI2quater A lists");
    }
    // SI2quater FDD: bandwidth 4, index start 9, frequency 10700 with Indic0 and three cells (W 100, 50, 7: codes 100, 661 = 149 with diversity, 107),
    // frequency 10725 with one cell (W 321). Range formula by hand: cell 2 = (100 - 512 + 50) mod 1023 -> 661, cell 3 = 100 + 7 = 107
    {
        W w(3, kSi2quater);
        w.put(0, 1); w.put(1, 1); w.put(0, 1); w.put(0, 4); w.put(0, 4);
        for (int i = 0; i < 7; i++) w.bit(0);
        w.bit(1); w.bit(1); w.put(9, 7); w.bit(0);                         // 3G neighbour cells, index start 9
        w.bit(1); w.bit(1); w.put(4, 3);                                   // FDD description with bandwidth 4
        w.bit(1); w.bit(0); w.put(10700, 14); w.bit(1); w.put(3, 5); w.put(100, 10); w.put(50, 9); w.put(7, 9);
        w.bit(1); w.bit(0); w.put(10725, 14); w.bit(0); w.put(1, 5); w.put(321, 10);
        w.bit(0);
        w.bit(0);                                                          // no TDD
        w.bit(1); w.put(7, 4); w.bit(0); w.bit(0); w.bit(0);               // 3G measurement parameters: Qsearch_I 7
        w.bit(0);
        w.hl(false);
        CHECK(w.pos <= 23 * 8, "frame B fits: %d", w.pos);
        Si2quaterRest r = parseRestSi2quater(w.f.data());
        CHECK(!r.truncated && r.hasIndexStart3g && r.indexStart3g == 9 && r.threeG.size() == 2, "SI2quater B frequencies %zu", r.threeG.size());
        CHECK(r.has3gMeas && r.qsearchI == 7, "SI2quater B Qsearch_I");
        if (r.threeG.size() == 2) {
            const ThreeGFreq& f = r.threeG[0];
            CHECK(f.uarfcn == 10700 && f.hasBandwidth && f.bandwidth == 4 && f.indic0 && f.cells.size() == 4, "SI2quater B first frequency (%zu cells)", f.cells.size());
            if (f.cells.size() == 4) {
                CHECK(f.cells[0].code == 0 && !f.cells[0].diversity, "Indic0 cell is code 0");
                CHECK(f.cells[1].code == 100 && !f.cells[1].diversity, "cell 1: %d", f.cells[1].code);
                CHECK(f.cells[2].code == 149 && f.cells[2].diversity, "cell 2: %d div %d", f.cells[2].code, (int)f.cells[2].diversity);
                CHECK(f.cells[3].code == 107 && !f.cells[3].diversity, "cell 3: %d", f.cells[3].code);
            }
            const ThreeGFreq& g = r.threeG[1];
            CHECK(g.uarfcn == 10725 && g.hasBandwidth && g.bandwidth == 4 && !g.indic0 && g.cells.size() == 1 && g.cells[0].code == 321, "SI2quater B second frequency");
        }
        CHECK(r.fddUarfcn.size() == 2 && r.fddUarfcn[1] == 10725, "SI2quater B UARFCN list");
    }
    // SI2quater TDD: frequency 10050 (no bandwidth) with three cells (W 200, 30, 9 on a 9 bit root: parameters 72 sync 1 / 101 sync 1 diversity 1 /
    // 81 sync 1) and frequency 10080 with Indic0 and one cell (W 13)
    {
        W w(3, kSi2quater);
        w.put(0, 1); w.put(0, 1); w.put(0, 1); w.put(0, 4); w.put(0, 4);
        for (int i = 0; i < 7; i++) w.bit(0);
        w.bit(1); w.bit(0); w.bit(0);                                      // 3G neighbour cells
        w.bit(0);                                                          // no FDD
        w.bit(1); w.bit(0);                                                // TDD description, no bandwidth
        w.bit(1); w.bit(0); w.put(10050, 14); w.bit(0); w.put(3, 5); w.put(200, 9); w.put(30, 8); w.put(9, 8);
        w.bit(1); w.bit(0); w.put(10080, 14); w.bit(1); w.put(1, 5); w.put(13, 9);
        w.bit(0);
        w.bit(0); w.bit(0);
        w.hl(false);
        CHECK(w.pos <= 23 * 8, "frame C fits: %d", w.pos);
        Si2quaterRest r = parseRestSi2quater(w.f.data());
        CHECK(!r.truncated && r.threeG.size() == 2 && r.fddUarfcn.empty() && r.tddUarfcn.size() == 2, "SI2quater C frequencies %zu", r.threeG.size());
        if (r.threeG.size() == 2) {
            const ThreeGFreq& f = r.threeG[0];
            CHECK(f.tdd && f.uarfcn == 10050 && !f.hasBandwidth && f.cells.size() == 3, "SI2quater C first frequency");
            if (f.cells.size() == 3) {
                CHECK(f.cells[0].code == 72 && f.cells[0].syncCase && !f.cells[0].diversity, "TDD cell 1: %d", f.cells[0].code);
                CHECK(f.cells[1].code == 101 && f.cells[1].syncCase && f.cells[1].diversity, "TDD cell 2: %d", f.cells[1].code);
                CHECK(f.cells[2].code == 81 && f.cells[2].syncCase && !f.cells[2].diversity, "TDD cell 3: %d", f.cells[2].code);
            }
            const ThreeGFreq& g = r.threeG[1];
            CHECK(g.tdd && g.uarfcn == 10080 && g.indic0 && g.cells.size() == 2 && g.cells[0].code == 0 && g.cells[1].code == 13, "SI2quater C second frequency");
        }
    }
    // SI2quater E-UTRAN: Rel-5 .. Rel-8 additions, two groups of neighbour frequencies with their reselection parameters
    {
        W w(3, kSi2quater);
        w.put(0, 1); w.put(0, 1); w.put(0, 1); w.put(0, 4); w.put(0, 4);
        for (int i = 0; i < 7; i++) w.bit(0);
        w.bit(0);                                                          // no 3G neighbour cells
        w.bit(0); w.bit(0);                                                // no 3G measurement / GPRS 3G parameters
        w.hl(true); w.bit(0); w.bit(0);                                    // Rel-5 (nothing)
        w.hl(true); w.bit(1);                                              // Rel-6
        w.hl(true); w.bit(0); w.bit(0);                                    // Rel-7
        w.hl(true);                                                        // Rel-8
        w.bit(1);                                                          // priority and E-UTRAN parameters
        w.bit(0); w.bit(0);                                                // no serving cell priority, no 3G priority
        w.bit(1); w.put(0, 3); w.bit(0); w.bit(0);                         // E-UTRAN parameters, no measurement descriptions
        w.bit(1);                                                          // repeated neighbour cells: group 1
        w.bit(1); w.put(1300, 16); w.bit(1); w.put(3, 3);
        w.bit(1); w.put(3050, 16); w.bit(0);
        w.bit(0);
        w.bit(1); w.put(5, 3); w.put(14, 5); w.bit(1); w.put(8, 5); w.bit(0);
        w.bit(1);                                                          // group 2
        w.bit(1); w.put(6200, 16); w.bit(0);
        w.bit(0);
        w.bit(0); w.put(20, 5); w.bit(0); w.bit(1); w.put(11, 5);
        w.bit(0);
        w.bit(0); w.bit(0);                                                // no CSG descriptions
        CHECK(w.pos <= 23 * 8, "frame D fits: %d", w.pos);
        Si2quaterRest r = parseRestSi2quater(w.f.data());
        CHECK(!r.truncated && r.eutran.size() == 2 && !r.has3gNeighbours, "SI2quater D groups %zu", r.eutran.size());
        if (r.eutran.size() == 2) {
            const EutranGroup& g = r.eutran[0];
            CHECK(g.freqs.size() == 2 && g.freqs[0].earfcn == 1300 && g.freqs[0].hasBandwidth && g.freqs[0].bandwidth == 3 && g.freqs[1].earfcn == 3050 && !g.freqs[1].hasBandwidth, "E-UTRAN group 1 frequencies");
            CHECK(g.hasPriority && g.priority == 5 && g.threshHigh == 14 && g.hasThreshLow && g.threshLow == 8 && !g.hasQrxlevmin, "E-UTRAN group 1 parameters");
            const EutranGroup& h = r.eutran[1];
            CHECK(h.freqs.size() == 1 && h.freqs[0].earfcn == 6200 && !h.hasPriority && h.threshHigh == 20 && !h.hasThreshLow && h.hasQrxlevmin && h.qrxlevmin == 11, "E-UTRAN group 2");
        }
    }
    // SI2quater E-UTRAN behind a serving cell priority, a 3G priority description and E-UTRAN measurement parameters (all skipped correctly)
    {
        W w(3, kSi2quater);
        w.put(0, 1); w.put(0, 1); w.put(0, 1); w.put(0, 4); w.put(0, 4);
        for (int i = 0; i < 7; i++) w.bit(0);
        w.bit(0); w.bit(0); w.bit(0);
        w.hl(true); w.bit(0); w.bit(0);
        w.hl(true); w.bit(0);
        w.hl(true); w.bit(0); w.bit(0);
        w.hl(true);
        w.bit(1);
        w.bit(1); w.put(0x5A5A, 15);                                       // serving cell priority parameters
        w.bit(1); w.put(0, 2); w.bit(1); w.put(0x1ABC, 13); w.bit(0);      // 3G priority: default parameters, no repeated ones
        w.bit(1); w.put(0, 3);                                             // E-UTRAN parameters
        w.bit(1); w.put(5, 4); w.bit(1); w.put(1, 2); w.bit(0);            // measurement parameters: reporting flag 0 ...
        w.bit(1); w.put(4, 3); w.bit(1); w.put(9, 6); w.bit(0);            //   FDD reporting with threshold 2
        w.bit(0);                                                          //   no TDD reporting
        w.bit(0);                                                          // no GPRS E-UTRAN parameters
        w.bit(1);
        w.bit(1); w.put(9210, 16); w.bit(0);
        w.bit(0);
        w.bit(0); w.put(9, 5); w.bit(0); w.bit(0);
        w.bit(0);
        CHECK(w.pos <= 23 * 8, "frame E fits: %d", w.pos);
        Si2quaterRest r = parseRestSi2quater(w.f.data());
        CHECK(!r.truncated && r.eutran.size() == 1 && r.eutran[0].freqs.size() == 1 && r.eutran[0].freqs[0].earfcn == 9210 && r.eutran[0].threshHigh == 9, "SI2quater E E-UTRAN after the skipped trees");
    }
    // the instances of SI2quater are kept per index and start again when 3G_BA_IND changes
    {
        auto inst = [](int baInd, int index, int uarfcn) {
            W w(3, kSi2quater);
            w.put(0, 1); w.put(baInd, 1); w.put(0, 1); w.put(index, 4); w.put(1, 4);
            for (int i = 0; i < 7; i++) w.bit(0);
            w.bit(1); w.bit(0); w.bit(0); w.bit(1); w.bit(0); w.bit(1); w.bit(0); w.put(uarfcn, 14); w.bit(0); w.put(0, 5); w.bit(0);
            w.bit(0); w.bit(0); w.bit(0); w.hl(false);
            return w.f;
        };
        SiExt st;
        applySiExt(inst(0, 0, 10700).data(), st); applySiExt(inst(0, 1, 10725).data(), st);
        CHECK(st.si2qParts.size() == 2 && st.si2qParts[0].fddUarfcn.size() == 1 && st.si2qParts[0].fddUarfcn[0] == 10700 && st.si2qParts[1].fddUarfcn.size() == 1 && st.si2qParts[1].fddUarfcn[0] == 10725,
              "SI2quater instances kept by index (%zu)", st.si2qParts.size());
        applySiExt(inst(1, 1, 10750).data(), st);
        CHECK(st.si2qParts.size() == 2 && !st.si2qParts[0].present && st.si2qParts[1].fddUarfcn[0] == 10750, "3G_BA_IND change drops the old instances");
    }
    // SI13 GPRS options: L/H, change mark 5, change field 10, no mobile allocation, no PBCCH, RAC 170, SPGC 1, thr 6, NCO 2;
    // options NMO 1, T3168 4, T3192 3, DRX max 5, access burst 1, control ack 0, BS_CV_MAX 12, PAN (1, 2, 3), no extension;
    // power control alpha 6, T_AVG_W 10, T_AVG_T 12, PC_MEAS_CHAN 1, N_AVG_I 7
    {
        W w(3, kSi13);
        w.hl(true); w.put(5, 3); w.put(10, 4); w.bit(0); w.bit(0); w.put(170, 8); w.put(1, 1); w.put(6, 3); w.put(2, 2);
        w.put(1, 2); w.put(4, 3); w.put(3, 3); w.put(5, 3); w.put(1, 1); w.put(0, 1); w.put(12, 4);
        w.bit(1); w.put(1, 3); w.put(2, 3); w.put(3, 3); w.bit(0);
        w.bit(1); w.put(6, 4); w.put(10, 5); w.put(12, 5); w.put(1, 1); w.put(7, 4);
        GprsCellOptions o; GprsPowerControl p;
        CHECK(parseSi13Gprs(w.f.data(), o, p), "SI13 options parsed");
        CHECK(o.nmo == 1 && o.t3168 == 4 && o.t3192 == 3 && o.drxTimerMax == 5 && o.accessBurstType == 1 && o.controlAckType == 0 && o.bsCvMax == 12, "SI13 cell options");
        CHECK(o.hasPan && o.panDec == 1 && o.panInc == 2 && o.panMax == 3, "SI13 PAN");
        CHECK(p.present && p.alpha == 6 && p.tAvgW == 10 && p.tAvgT == 12 && p.pcMeasChan == 1 && p.nAvgI == 7, "SI13 power control");
        Si13Rest legacy = parseSi13Rest(w.f.data());
        CHECK(legacy.decoded && legacy.rac == 170, "the earlier SI13 decoder still reads the same frame");
    }
    // SI13 with a PBCCH: the options are not read
    {
        W w(3, kSi13);
        w.hl(true); w.put(0, 7); w.bit(0); w.bit(1);
        GprsCellOptions o; GprsPowerControl p;
        CHECK(!parseSi13Gprs(w.f.data(), o, p) && !o.present, "SI13 with PBCCH: no options");
    }
    // the new message types are system information
    {
        W w(3, kSi9);
        Bcch b; CHECK(parseBcch(w.f.data(), b) && b.ok, "SI9 accepted by parseBcch");
        W v(3, kSi21); CHECK(parseBcch(v.f.data(), b) && b.ok, "SI21 accepted");
        SiExt st; applySiExt(w.f.data(), st); applySiExt(v.f.data(), st);
        CHECK(st.hasSi9 && st.hasSi21, "SI9 and SI21 kept raw");
    }
    // SI9: RACH control parameters (max retransmissions code 2, tx-integer 11, cell barred, re-establishment not allowed, classes 3 and 12 barred)
    {
        W w(3, kSi9);
        w.put(2, 2); w.put(11, 4); w.bit(1); w.bit(1); w.put((1 << 3) | (1 << 12), 16);
        SiExt st; CHECK(applySiExt(w.f.data(), st) && st.hasSi9, "SI9 applied");
        const Si9Info& r = st.si9Info;
        CHECK(r.present && r.maxRetrans == 2 && r.txInteger == 11 && r.cellBarAccess && r.reestablishmentNotAllowed && r.acBarred == ((1 << 3) | (1 << 12)),
              "SI9 RACH: %d %d %d %d 0x%04X", r.maxRetrans, r.txInteger, (int)r.cellBarAccess, (int)r.reestablishmentNotAllowed, r.acBarred);
        W v(3, kSi9); v.put(0, 2); v.put(15, 4); v.bit(0); v.bit(0); v.put(0, 16);
        SiExt s2; applySiExt(v.f.data(), s2);
        CHECK(s2.si9Info.maxRetrans == 0 && s2.si9Info.txInteger == 15 && !s2.si9Info.cellBarAccess && !s2.si9Info.reestablishmentNotAllowed && s2.si9Info.acBarred == 0, "SI9 open cell");
    }
    // SI21: change mark 2, index 5, count 6, EAB authorization mask 0x2A5, subcategory 3; and one without EAB parameters
    {
        W w(3, kSi21);
        w.put(2, 2); w.put(5, 3); w.put(6, 3); w.bit(1); w.put(0x2A5, 10); w.put(3, 2);
        SiExt st; CHECK(applySiExt(w.f.data(), st) && st.hasSi21, "SI21 applied");
        const Si21Rest& r = st.si21Rest;
        CHECK(r.present && r.changeMark == 2 && r.index == 5 && r.count == 6 && r.hasEab && r.eabMask == 0x2A5 && r.eabSubcategory == 3, "SI21 fields: %d %d %d 0x%X %d", r.changeMark, r.index, r.count, r.eabMask, r.eabSubcategory);
        W v(3, kSi21); v.put(1, 2); v.put(0, 3); v.put(1, 3); v.bit(0);
        SiExt s2; applySiExt(v.f.data(), s2);
        CHECK(s2.si21Rest.present && s2.si21Rest.changeMark == 1 && s2.si21Rest.count == 1 && !s2.si21Rest.hasEab, "SI21 without EAB");
    }
    return testSummary("gsmr si ext");
}
