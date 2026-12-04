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

Si2quaterRest parseRestSi2quater(const uint8_t* m) {
    Si2quaterRest r; Bits b = at(m, 3);
    r.present = true;
    r.baInd = b.get(1); r.threeGBaInd = b.get(1); r.mpChangeMark = b.get(1); r.index = b.get(4); r.count = b.get(4);
    if (b.flag()) { r.hasMeasParam = true; r.gsmReportType = b.get(1); r.servingBandReporting = b.get(2); }
    // The GPRS RTD / BSIC / report priority / measurement parameter descriptions and the 3G lists are variable length trees: not decoded
    // beyond this point (the raw octets stay available).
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
    case kSi2quater: st.si2q = parseRestSi2quater(m); return true;
    case kSi13: { GprsCellOptions o; GprsPowerControl p; if (parseSi13Gprs(m, o, p)) { st.gprsOpts = o; st.gprsPower = p; } return true; }
    case kSi9: std::copy(m, m + 23, st.si9.begin()); st.hasSi9 = true; return true;
    case kSi21: std::copy(m, m + 23, st.si21.begin()); st.hasSi21 = true; return true;
    case kSi23: std::copy(m, m + 23, st.si23.begin()); st.hasSi23 = true; return true;
    default: return false;
    }
}

} // namespace dect2::gsmr
