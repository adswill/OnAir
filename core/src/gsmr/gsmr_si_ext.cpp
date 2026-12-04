// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// GSM-R rest octets of the public BCCH system information (gsmr_si_ext.h).
#include "dect2/gsmr/gsmr_si_ext.h"
#include <algorithm>

namespace dect2::gsmr {

namespace {

struct Bits {
    const uint8_t* d; int pos, end; bool over = false;
    int get(int n) {
        int v = 0;
        for (int i = 0; i < n; i++, pos++) {
            if (pos >= end) { over = true; v <<= 1; continue; }
            v = (v << 1) | ((d[pos >> 3] >> (7 - (pos & 7))) & 1);
        }
        return v;
    }
    bool flag() { return get(1) != 0; }                                   // a 0 | 1 flag
    bool hl() {                                                           // a L | H bit: H when it differs from the 0x2B padding
        if (pos >= end) { over = true; pos++; return false; }
        const int pad = (0x2B >> (7 - (pos & 7))) & 1;
        return get(1) != pad;
    }
    bool left() const { return !over && pos < end; }
};

Bits at(const uint8_t* m, int octet) { return Bits{m, octet * 8, 23 * 8}; }

void optSel(Bits& b, RestFlags& r, CellRest& cr) {
    if (b.hl()) {
        r.selParams = true; cr.present = true;
        cr.cbq = b.flag(); cr.reselOffset = b.get(6); cr.tempOffset = b.get(3); cr.penaltyTime = b.get(5);
    }
}

void gprsInd(Bits& b, RestFlags& r) {
    r.gprs = true; r.raColour = b.get(3); r.si13OnExt = b.flag();
}

} // namespace

Si4Cbch parseSi4Layout(const uint8_t* m) {
    Si4Cbch c;
    int i = 13;
    if (m[i] == 0x64 && i + 4 < 23) {
        c.hasChannel = true;
        const uint8_t a = m[i + 1], bb = m[i + 2], cc = m[i + 3];
        c.chanType = a >> 3; c.tn = a & 7; c.tsc = bb >> 5; c.hopping = (bb & 0x10) != 0;
        if (!c.hopping) c.arfcn = ((bb & 3) << 8) | cc;
        else { c.maio = (bb & 0x0F) << 2 | (cc >> 6); c.hsn = cc & 0x3F; }
        i += 4;
    }
    if (m[i] == 0x72 && i + 1 < 23) {
        const int len = m[i + 1];
        if (i + 2 + len <= 23) {
            c.hasMa = true; c.ma.assign(m + i + 2, m + i + 2 + len);
            i += 2 + len;
        }
    }
    c.restAt = i;
    return c;
}

RestFlags parseRestSi1(const uint8_t* m) {
    RestFlags r; Bits b = at(m, 19);
    if (b.hl()) { r.nchPosition = true; r.nchPos = b.get(5); }
    r.band1800 = b.hl();
    return r;
}

RestFlags parseRestSi3(const uint8_t* m) {
    RestFlags r; CellRest cr; Bits b = at(m, 19);
    optSel(b, r, cr);
    if (b.hl()) { r.hasPowerOffset = true; r.powerOffset = b.get(2); }
    r.si2terInd = b.hl();
    r.earlyClassmark = b.hl();
    if (b.hl()) { r.hasScheduling = true; r.where = b.get(3); }
    if (b.hl()) gprsInd(b, r);
    r.threeGEarly = b.hl();
    if (b.hl()) { r.hasSi2qPos = true; r.si2qOnExt = b.flag(); }
    if (!r.gprs) { r.hasSi13altPos = true; r.si13altOnExt = b.flag(); }
    if (b.hl()) { r.hasSi21 = true; r.si21OnExt = b.flag(); }
    return r;
}

RestFlags parseRestSi4(const uint8_t* m, int atOctet) {
    RestFlags r; CellRest cr; Bits b = at(m, atOctet);
    optSel(b, r, cr);
    if (b.hl()) { r.hasPowerOffset = true; r.powerOffset = b.get(2); }
    if (b.hl()) gprsInd(b, r);
    if (b.hl()) {                                  // SI4 rest octets S
        if (b.hl()) {                              // LSA parameters
            r.hasLsa = true; b.get(3); b.get(3);
            if (b.flag()) { b.get(12); b.get(12); }
        }
        if (b.hl()) { r.hasCellId = true; r.cellId = (uint16_t)b.get(16); }
        if (b.hl()) {                              // LSA ID information
            r.hasLsa = true;
            do { if (b.flag()) b.get(10); else b.get(24); } while (b.left() && b.flag());
        }
        if (b.left() && b.hl()) { r.hasCbq3 = true; r.cbq3 = b.get(2); }
        if (b.left() && b.flag()) { r.hasSi13altPos = true; r.si13altOnExt = b.flag(); }
    }
    return r;
}

Si2terRest parseRestSi2ter(const uint8_t* m) {
    Si2terRest r; Bits b = at(m, 19);
    if (b.hl()) {
        r.present = true;
        r.mpChangeMark = b.get(1); r.threeGChangeMark = b.get(1); r.index = b.get(3); r.count = b.get(3);
        if (b.flag()) {
            b.get(2); r.hasFdd = true; r.fddUarfcn = b.get(14);
            if (b.flag()) { r.fddBw = true; r.fddBandwidth = b.get(3); }
        }
        if (b.flag()) {
            b.get(2); r.hasTdd = true; r.tddUarfcn = b.get(14);
            if (b.flag()) { r.tddBw = true; r.tddBandwidth = b.get(3); }
        }
        if (b.flag()) {
            r.hasMeas = true; r.qsearchI = b.get(4);
            if (b.flag()) { r.hasFddPar = true; r.fddQoffset = b.get(4); r.fddQmin = b.get(3); }
            if (b.flag()) { r.hasTddPar = true; r.tddQoffset = b.get(4); }
        }
    }
    return r;
}

namespace {

// The variable length trees of the SI2quater rest octets ahead of the 3G lists (44.018 10.5.2.33b; structure after the field layout of the
// specification, nothing copied). Each one only has to be walked: the values are not used. Loops stop when the message ends.
void skipRtd(Bits& b) {
    if (b.flag()) {                                            // RTD6
        if (b.flag()) b.get(5);
        bool more = b.flag();                                  // 0 = RTD values follow
        while (!more && !b.over) { b.get(6); more = b.flag(); }
        bool done = b.flag();                                  // 0 = another frequency follows
        while (!done && !b.over) {
            more = b.flag();
            while (!more && !b.over) { b.get(6); more = b.flag(); }
            done = b.flag();
        }
    }
    if (b.flag() && b.flag()) {                                // RTD12
        if (b.flag()) b.get(5);
        while (!b.over && !b.flag()) b.get(12);
        while (!b.over && !b.flag()) { while (!b.over && !b.flag()) b.get(12); }
    }
}

void skipBsic(Bits& b) {
    if (b.flag()) b.get(5);
    b.get(6);
    int n = b.get(7);
    while (n-- > 0 && !b.over) b.get(7);
}

void skipReportPriority(Bits& b) { int n = b.get(7); while (n-- > 0 && !b.over) b.get(1); }

void skipGprsMeasParam(Bits& b) {
    b.get(3);
    if (b.flag()) b.get(2);
    if (b.flag()) b.get(2);
    b.get(2);
    for (int i = 0; i < 5; i++) if (b.flag()) b.get(6);       // 900, 1800, 400, 1900, 850
}

const int kNtoP[32] = {0, 10, 19, 28, 36, 44, 52, 60, 67, 74, 81, 88, 95, 102, 109, 116, 122};          // FDD: bits of the cell field for n cells
const int kNtoQ[32] = {0, 9, 17, 25, 32, 39, 46, 53, 59, 65, 71, 77, 83, 89, 95, 101, 106, 111, 116, 121, 126};   // TDD

// FDD / TDD cell information: Indic0, the cell count code n (= the number of cells in the field) and the field of W values. P(n) bits.
bool threeGCells(Bits& b, ThreeGFreq& f) {
    f.indic0 = b.flag();
    const int n = b.get(5);
    const int maxN = f.tdd ? 20 : 16;
    if (n > maxN) return false;                                // reserved count: the field length is not known
    const int bits = f.tdd ? kNtoQ[n] : kNtoP[n];
    const int start = b.pos, rootBits = f.tdd ? 9 : 10;
    if (f.indic0) f.cells.push_back(ThreeGCell{});
    std::vector<int> w(1, 0);
    int wsize = rootBits, nwi = 1, jwi = 0;
    for (int i = 0; i < n && !b.over && wsize > 0; i++) {
        const int v = b.get(wsize);
        if (v == 0) break;
        w.push_back(v);
        if (++jwi == nwi) { jwi = 0; nwi <<= 1; wsize--; }
    }
    for (int k = 1; k < (int)w.size(); k++) {
        const int v = rangeFormulaValue(w, k, rootBits) % 1024;
        ThreeGCell c;
        if (f.tdd) { c.code = v & 0x7F; c.syncCase = ((v >> 7) & 1) != 0; c.diversity = ((v >> 8) & 1) != 0; }
        else { c.code = v & 0x1FF; c.diversity = ((v >> 9) & 1) != 0; }
        f.cells.push_back(c);
    }
    b.pos = start + bits;
    return !b.over;
}

// UTRAN FDD / TDD description: an optional bandwidth, then the repeated frequencies (a reserved bit, the 14 bit UARFCN and the cells)
void threeGDescription(Bits& b, Si2quaterRest& r, bool tdd) {
    bool hasBw = false; int bw = 0;
    if (b.flag()) { hasBw = true; bw = b.get(3); }
    while (!b.over && b.flag()) {
        ThreeGFreq f; f.tdd = tdd; f.hasBandwidth = hasBw; f.bandwidth = bw;
        b.get(1);                                              // reserved for earlier versions
        f.uarfcn = b.get(14);
        const bool ok = threeGCells(b, f);
        if (b.over) { r.truncated = true; return; }
        (tdd ? r.tddUarfcn : r.fddUarfcn).push_back(f.uarfcn);
        r.threeG.push_back(f);
        if (!ok) { r.truncated = true; return; }
    }
}

void eutranMeasParam(Bits& b) {                                // E-UTRAN measurement parameters description
    b.get(4); b.get(1); b.get(2);                              // Qsearch_C_E-UTRAN_Initial, reporting quantity, multirat reporting
    auto threshold = [&]() { if (b.flag()) { b.get(6); } if (b.flag()) b.get(3); };   // threshold 2, offset
    if (!b.flag()) {
        if (b.flag()) { b.get(3); threshold(); }               // FDD reporting
        if (b.flag()) { b.get(3); threshold(); }               // TDD reporting
    } else {
        if (b.flag()) { b.get(6); threshold(); }
        if (b.flag()) { b.get(6); threshold(); }
        b.get(1);                                              // reporting granularity
    }
}

void gprsEutranMeasParam(Bits& b) {
    b.get(4); b.get(1); b.get(2);
    if (b.flag()) { b.get(3); if (b.flag()) b.get(6); if (b.flag()) b.get(3); }
    if (b.flag()) { b.get(3); if (b.flag()) b.get(6); if (b.flag()) b.get(3); }
}

void eutranNeighbours(Bits& b, Si2quaterRest& r) {             // priority and E-UTRAN parameters description
    if (b.flag()) b.get(15);                                   // serving cell priority parameters
    if (b.flag()) {                                            // 3G priority parameters
        b.get(2);
        if (b.flag()) b.get(13);
        while (!b.over && b.flag()) {
            while (!b.over && b.flag()) b.get(5);
            if (b.flag()) b.get(3);
            b.get(5);
            if (b.flag()) b.get(5);
            if (b.flag()) b.get(5);
        }
    }
    if (!b.flag()) return;                                     // E-UTRAN parameters description
    b.get(3);                                                  // CCN active, start, stop
    if (b.flag()) eutranMeasParam(b);
    if (b.flag()) gprsEutranMeasParam(b);
    while (!b.over && b.flag()) {
        EutranGroup g;
        while (!b.over && b.flag()) {
            EutranFreq f; f.earfcn = b.get(16);
            if (b.flag()) { f.hasBandwidth = true; f.bandwidth = b.get(3); }
            g.freqs.push_back(f);
        }
        if (b.flag()) { g.hasPriority = true; g.priority = b.get(3); }
        g.threshHigh = b.get(5);
        if (b.flag()) { g.hasThreshLow = true; g.threshLow = b.get(5); }
        if (b.flag()) { g.hasQrxlevmin = true; g.qrxlevmin = b.get(5); }
        if (b.over) { r.truncated = true; return; }
        r.eutran.push_back(g);
    }
}

} // namespace

Si2quaterRest parseRestSi2quater(const uint8_t* m) {
    Si2quaterRest r; Bits b = at(m, 3);
    r.present = true;
    r.baInd = b.get(1); r.threeGBaInd = b.get(1); r.mpChangeMark = b.get(1); r.index = b.get(4); r.count = b.get(4);
    if (b.flag()) { r.hasMeasParam = true; r.gsmReportType = b.get(1); r.servingBandReporting = b.get(2); }
    if (b.flag()) skipRtd(b);                                  // GPRS real time difference description
    if (b.flag()) skipBsic(b);                                 // GPRS BSIC description
    if (b.flag()) skipReportPriority(b);                       // GPRS report priority description
    if (b.flag()) skipGprsMeasParam(b);                        // GPRS measurement parameters description
    if (b.flag()) {                                            // NC measurement parameters
        r.hasNc = true; r.ncOrder = b.get(2);
        if (b.flag()) b.get(9);
    }
    if (b.flag()) { const int n = b.get(8); b.get(n + 1); }    // SI2quater extension information (CCN support): n + 1 bits follow
    if (b.over) { r.truncated = true; return r; }
    if (b.flag()) {                                            // 3G neighbour cell description
        r.has3gNeighbours = true;
        if (b.flag()) { r.hasIndexStart3g = true; r.indexStart3g = b.get(7); }
        if (b.flag()) b.get(7);                                // absolute index start EMR
        if (b.flag()) threeGDescription(b, r, false);
        if (!r.truncated && b.flag()) threeGDescription(b, r, true);
    }
    if (r.truncated || b.over) { r.truncated = true; return r; }
    if (b.flag()) {                                            // 3G measurement parameters description
        r.has3gMeas = true; r.qsearchI = b.get(4); b.get(1);
        if (b.flag()) b.get(10);
        if (b.flag()) b.get(6);
    }
    if (b.flag()) {                                            // GPRS 3G measurement parameters description
        b.get(5);
        if (b.flag()) { b.get(1); b.get(2); }
        if (b.flag()) b.get(6);
        if (b.flag()) b.get(2);
        if (b.flag()) b.get(6);
    }
    if (b.over) { r.truncated = true; return r; }
    // Additions in Rel-5 .. Rel-8 follow behind null breakpoints (an L / H bit: L, or the end of the message, ends the message)
    if (b.left() && b.hl()) {                                  // Rel-5
        if (b.flag()) b.get(7);
        if (b.flag()) { if (b.flag()) b.get(6); }
        if (b.left() && b.hl()) {                              // Rel-6
            b.get(1);
            if (b.left() && b.hl()) {                          // Rel-7
                if (b.flag()) b.get(6);
                if (b.flag()) b.get(6);
                if (b.left() && b.hl()) {                      // Rel-8
                    if (b.flag()) eutranNeighbours(b, r);
                }
            }
        }
    }
    if (b.over) r.truncated = true;
    return r;
}

Si9Info parseSi9(const uint8_t* m) {
    Si9Info r; r.present = true;
    r.maxRetrans = m[3] >> 6; r.txInteger = (m[3] >> 2) & 15;
    r.cellBarAccess = (m[3] & 2) != 0; r.reestablishmentNotAllowed = (m[3] & 1) != 0;
    r.acBarred = (uint16_t)((m[4] << 8) | m[5]);
    return r;
}

Si21Rest parseRestSi21(const uint8_t* m) {
    Si21Rest r; Bits b = at(m, 3);
    r.present = true;
    r.changeMark = b.get(2); r.index = b.get(3); r.count = b.get(3);
    if (b.flag()) { r.hasEab = true; r.eabMask = b.get(10); r.eabSubcategory = b.get(2); }
    if (b.over) r = Si21Rest();
    return r;
}

bool parseSi13Gprs(const uint8_t* m, GprsCellOptions& o, GprsPowerControl& p) {
    // Only when the SI13 rest octets carry no GPRS mobile allocation and no PBCCH (the layout up to the options is then fixed): octet 3 has the
    // L/H bit, the change mark and the change field; octet 4 the two absent flags and the RAC; the options start after the 14 bits that follow
    Bits b = at(m, 4);
    if (b.flag() || b.flag()) return false;
    b.get(8);                              // RAC
    b.get(1 + 3 + 2);                      // SPGC_CCCH_SUP, PRIORITY_ACCESS_THR, NETWORK_CONTROL_ORDER
    // the options follow the NCO immediately
    o.present = true;
    o.nmo = b.get(2); o.t3168 = b.get(3); o.t3192 = b.get(3); o.drxTimerMax = b.get(3); o.accessBurstType = b.get(1); o.controlAckType = b.get(1); o.bsCvMax = b.get(4);
    if (b.flag()) { o.hasPan = true; o.panDec = b.get(3); o.panInc = b.get(3); o.panMax = b.get(3); }
    if (b.flag()) {                        // extension length (6 bits) then that many + 1 bits: skipped
        const int n = b.get(6) + 1; b.get(n);
    }
    if (b.flag()) {
        p.present = true;
        p.alpha = b.get(4); p.tAvgW = b.get(5); p.tAvgT = b.get(5); p.pcMeasChan = b.get(1); p.nAvgI = b.get(4);
    }
    if (b.over) { o = GprsCellOptions(); p = GprsPowerControl(); return false; }
    return true;
}

bool applySiExt(const uint8_t* m, SiExt& st) {
    if ((m[0] & 3) != 1 || m[1] != 0x06) return false;
    switch (m[2]) {
    case kSi1: st.si1 = parseRestSi1(m); st.hasSi1 = true; return true;
    case kSi3: st.si3 = parseRestSi3(m); st.hasSi3 = true; {
        RestFlags r; CellRest cr; Bits b = at(m, 19); optSel(b, r, cr); st.cellRest = cr; }
        return true;
    case kSi4: {
        st.cbch = parseSi4Layout(m);
        st.si4 = parseRestSi4(m, st.cbch.restAt); st.hasSi4 = true;
        RestFlags r; CellRest cr; Bits b = at(m, st.cbch.restAt); optSel(b, r, cr); st.cellRest = cr;
        return true; }
    case kSi7: st.si7 = parseRestSi4(m, 3); st.hasSi7 = true; return true;
    case kSi8: st.si8 = parseRestSi4(m, 3); st.hasSi8 = true; return true;
    case kSi2ter: st.si2ter = parseRestSi2ter(m); return true;
    case kSi2quater: {
        Si2quaterRest q = parseRestSi2quater(m);
        // The 3G / 4G lists are spread over the instances (index 0 .. count): keep one per index, start again when the 3G list changed
        if (st.si2q.present && st.si2q.threeGBaInd != q.threeGBaInd) st.si2qParts.clear();
        const size_t idx = (size_t)q.index;
        if (st.si2qParts.size() <= idx) st.si2qParts.resize(idx + 1);
        st.si2qParts[idx] = q;
        st.si2q = q;
        return true; }
    case kSi13: { GprsCellOptions o; GprsPowerControl p; if (parseSi13Gprs(m, o, p)) { st.gprsOpts = o; st.gprsPower = p; } return true; }
    case kSi9: std::copy(m, m + 23, st.si9.begin()); st.hasSi9 = true; st.si9Info = parseSi9(m); return true;
    case kSi21: std::copy(m, m + 23, st.si21.begin()); st.hasSi21 = true; st.si21Rest = parseRestSi21(m); return true;
    case kSi23: std::copy(m, m + 23, st.si23.begin()); st.hasSi23 = true; return true;
    default: return false;
    }
}

} // namespace dect2::gsmr
