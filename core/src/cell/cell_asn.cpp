// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Cell towers: UPER of the LTE broadcast system information (36.331). One description of each message serves both directions (the
// Coder reads or writes), so the test signal's encoder and the receiver's parser cannot drift apart; the real cells check both.
#include "dect2/cell/cell_asn.h"
#include <algorithm>
#include <cstdio>

namespace dect2::cell {

int bitsFor(long n) { int b = 0; while ((1L << b) < n) b++; return b; }

uint32_t BitReader::u(int n) {
    uint32_t v = 0;
    for (int i = 0; i < n; i++) {
        if (p_ >= b_.size()) { err_ = true; v <<= 1; continue; }
        v = (v << 1) | b_[p_++];
    }
    return v;
}

int BitReader::range(int lo, int hi) { return lo + (int)u(bitsFor((long)hi - lo + 1)); }

bool BitReader::skipExtensions() {
    // normally small length of the extension bitmap, the bitmap, then one open type per present addition
    if (bit()) { err_ = true; return false; }
    const int n = (int)u(6) + 1;
    std::vector<bool> pres((size_t)n);
    for (int i = 0; i < n; i++) pres[(size_t)i] = bit();
    for (int i = 0; i < n; i++) {
        if (!pres[(size_t)i]) continue;
        size_t len = u(8);
        if (len & 0x80) {
            if (len & 0x40) { err_ = true; return false; }   // fragmented: not in system information
            len = ((len & 0x3f) << 8) | u(8);
        }
        skip(len * 8);
    }
    return ok();
}

void BitWriter::range(int v, int lo, int hi) { u((uint32_t)(v - lo), bitsFor((long)hi - lo + 1)); }

std::string plmnText(const Plmn& p) {
    char b[24];
    if (p.mncDigits == 3) snprintf(b, sizeof b, "%03d-%03d", p.mcc, p.mnc);
    else snprintf(b, sizeof b, "%03d-%02d", p.mcc, p.mnc);
    return b;
}

// AC-BarringConfig (TS 36.331 ASN.1 in SystemInformationBlockType2, spec line 16733): ac-BarringFactor ENUMERATED { p00, p05, ..., p95 } (16 values)
// and ac-BarringTime ENUMERATED { s4, s8, ..., s512 } (8 values); the names carry the percentage and the seconds.
std::string lteBarringText(int factor, int time) {
    static const int kPct[16] = {0, 5, 10, 15, 20, 25, 30, 40, 50, 60, 70, 75, 80, 85, 90, 95};
    static const int kSec[8] = {4, 8, 16, 32, 64, 128, 256, 512};
    if (factor < 0 || factor > 15) return "";
    const int t = time < 0 ? 0 : (time > 7 ? 7 : time);
    char b[64];
    snprintf(b, sizeof b, "%d %%, %d s", kPct[factor], kSec[t]);
    return b;
}

static const int kQOff[31] = {-24, -22, -20, -18, -16, -14, -12, -10, -8, -6, -5, -4, -3, -2, -1, 0, 1, 2, 3, 4, 5, 6, 8, 10, 12, 14, 16, 18, 20, 22, 24};
int qOffsetDb(int i) { return (i >= 0 && i < 31) ? kQOff[i] : 0; }
int qOffsetIdx(int db) { for (int i = 0; i < 31; i++) if (kQOff[i] == db) return i; return 15; }

namespace {

struct Coder {
    BitReader* r = nullptr;
    BitWriter* w = nullptr;
    bool rd() const { return r != nullptr; }
    bool ok() const { return !r || r->ok(); }
    void u(uint32_t& v, int n) { if (r) v = r->u(n); else w->u(v, n); }
    void i(int& v, int lo, int hi) { if (r) v = r->range(lo, hi); else w->range(std::max(lo, std::min(hi, v)), lo, hi); }
    void b(bool& v) { if (r) v = r->bit(); else w->bit(v); }
    void skipI(int lo, int hi, int def = 0) { int t = def; i(t, lo, hi); }
    void skipB() { bool t = false; b(t); }
    void ev(int& val, const int* tab, int n) {      // ENUMERATED stored as its value from tab
        int idx = 0;
        if (!r) { for (int k = 0; k < n; k++) if (tab[k] == val) idx = k; }
        i(idx, 0, n - 1);
        if (r) val = tab[idx];
    }
    void ext(bool& e) { if (!r) e = false; b(e); }
    void tail(bool e) { if (r && e) r->skipExtensions(); }
};

const int kPreambles[16] = {4, 8, 12, 16, 20, 24, 28, 32, 36, 40, 44, 48, 52, 56, 60, 64};
const int kTransMax[11] = {3, 4, 5, 6, 7, 8, 10, 20, 50, 100, 200};
const int kRaWin[8] = {2, 3, 4, 5, 6, 7, 8, 10};
const int kModCoeff[4] = {2, 4, 8, 16};
const int kPagCycle[4] = {32, 64, 128, 256};
const int kT300[8] = {100, 200, 300, 400, 600, 1000, 1500, 2000};
const int kT310[7] = {0, 50, 100, 200, 500, 1000, 2000};
const int kN310[8] = {1, 2, 3, 4, 6, 8, 10, 20};
const int kT311[7] = {1000, 3000, 5000, 10000, 15000, 20000, 30000};
const int kN311[8] = {1, 2, 3, 4, 5, 6, 8, 10};
const int kTa[8] = {500, 750, 1280, 1920, 2560, 5120, 10240, -1};
const int kRb[6] = {6, 15, 25, 50, 75, 100};
const int kSiPer[7] = {8, 16, 32, 64, 128, 256, 512};
const int kSiWin[7] = {1, 2, 5, 10, 15, 20, 40};
const int kQHyst[16] = {0, 1, 2, 3, 4, 5, 6, 8, 10, 12, 14, 16, 18, 20, 22, 24};

void plmnId(Coder& c, Plmn& p, Plmn& prev) {
    bool hasMcc = !c.rd() ? true : false;
    c.b(hasMcc);
    if (hasMcc) {
        int d[3] = {p.mcc / 100, p.mcc / 10 % 10, p.mcc % 10};
        for (int& x : d) c.i(x, 0, 9);
        if (c.rd()) p.mcc = d[0] * 100 + d[1] * 10 + d[2];
    } else if (c.rd()) p.mcc = prev.mcc;
    bool three = p.mncDigits == 3;
    c.b(three);   // SIZE (2..3)
    if (c.rd()) p.mncDigits = three ? 3 : 2;
    if (three) { int d[3] = {p.mnc / 100, p.mnc / 10 % 10, p.mnc % 10}; for (int& x : d) c.i(x, 0, 9); if (c.rd()) p.mnc = d[0] * 100 + d[1] * 10 + d[2]; }
    else { int d[2] = {p.mnc / 10, p.mnc % 10}; for (int& x : d) c.i(x, 0, 9); if (c.rd()) p.mnc = d[0] * 10 + d[1]; }
    prev = p;
}

// SIB1's non-critical extensions (36.331): v890 { lateNonCriticalExtension OCTET STRING (CONTAINING v8h0), nonCriticalExtension v920 },
// v8h0 { multiBandInfoList SEQUENCE (SIZE (1..8)) OF FreqBandIndicator (1..64), nonCriticalExtension v9e0 },
// v9e0 { freqBandIndicator-v9e0 (65..256), multiBandInfoList-v9e0 SEQUENCE (SIZE (1..8)) OF SEQUENCE { freqBandIndicator-v9e0 OPTIONAL }, ... },
// v920 { ims-EmergencySupport-r9 ENUMERATED {true} OPTIONAL, ... }. Read as far as these; later additions are left alone.
bool needsExt(const LteSib1& s) { return s.band > 64 || !s.multiBands.empty() || s.imsEmergency; }

void sib1V8h0(Coder& c, LteSib1& s) {
    std::vector<int> root, hi;   // the root list (1..64) and, for each entry, its v9e0 band (0: none)
    for (int b : s.multiBands) { root.push_back(b > 64 ? 64 : b); hi.push_back(b > 64 ? b : 0); }
    bool hasList = !root.empty();
    bool hasV9e0 = s.band > 64 || std::any_of(hi.begin(), hi.end(), [](int v) { return v > 0; });
    c.b(hasList); c.b(hasV9e0);
    if (hasList) {
        int n = (int)root.size(); c.i(n, 1, 8);
        if (c.rd()) { root.assign((size_t)n, 0); hi.assign((size_t)n, 0); }
        for (int& b : root) c.i(b, 1, 64);
    }
    if (hasV9e0 && c.ok()) {
        bool hasFbi = s.band > 64, hasMl = std::any_of(hi.begin(), hi.end(), [](int v) { return v > 0; }), hasNce = false;
        c.b(hasFbi); c.b(hasMl); c.b(hasNce);
        int fbi = s.band > 64 ? s.band : 65;
        if (hasFbi) { c.i(fbi, 65, 256); if (c.rd() && c.ok()) s.band = fbi; }
        if (hasMl) {
            int n = (int)hi.size(); c.i(n, 1, 8);
            if (c.rd()) hi.assign((size_t)n, 0);
            for (int& v : hi) {
                bool has = v > 0; c.b(has);
                int t = v > 0 ? v : 65;
                if (has) { c.i(t, 65, 256); if (c.rd()) v = t; }
            }
        }
    }
    if (c.rd() && c.ok()) {
        s.multiBands.clear();
        for (size_t k = 0; k < root.size(); k++) s.multiBands.push_back(k < hi.size() && hi[k] > 0 ? hi[k] : root[k]);
    }
}

void sib1Ext(Coder& c, LteSib1& s) {
    // v890
    bool hasLate = !s.multiBands.empty() || s.band > 64, hasV920 = s.imsEmergency;
    c.b(hasLate); c.b(hasV920);
    if (hasLate) {
        if (c.rd()) {
            BitReader& r = *c.r;
            size_t len = r.u(8);
            if (len & 0x80) { if (len & 0x40) { r.fail(); return; } len = ((len & 0x3f) << 8) | r.u(8); }
            const size_t start = r.pos();
            if (!r.ok()) return;
            Bits inner;
            for (size_t k = 0; k < len * 8 && r.ok(); k++) inner.push_back((uint8_t)r.bit());
            if (!r.ok()) return;
            BitReader ir(inner);
            Coder ic; ic.r = &ir;
            sib1V8h0(ic, s);
            (void)start;
        } else {
            BitWriter iw;
            Coder ic; ic.w = &iw;
            sib1V8h0(ic, s);
            iw.padOctet();
            const size_t len = iw.bits().size() / 8;
            if (len < 128) c.w->u((uint32_t)len, 8); else c.w->u((uint32_t)(0x8000 | len), 16);
            for (uint8_t v : iw.bits()) c.w->bit(v != 0);
        }
    }
    if (hasV920 && c.ok()) {
        bool hasIms = s.imsEmergency, hasCsi = false, hasNce = false;
        c.b(hasIms); c.b(hasCsi); c.b(hasNce);
        if (hasIms) { int t = 0; c.i(t, 0, 0); }   // ENUMERATED {true}: no bits
        if (c.rd() && c.ok()) s.imsEmergency = hasIms;
    }
}

void sib1(Coder& c, LteSib1& s) {
    bool hasPmax = s.pMax != -99, hasTdd = s.tdd, hasNce = !c.rd() && needsExt(s);
    c.b(hasPmax); c.b(hasTdd); c.b(hasNce);
    // cellAccessRelatedInfo
    bool hasCsgId = false;
    c.b(hasCsgId);
    int n = (int)s.plmns.size();
    c.i(n, 1, 6);
    if (c.rd()) s.plmns.assign((size_t)n, Plmn());
    Plmn prev;
    for (auto& p : s.plmns) {
        plmnId(c, p, prev);
        int res = p.reserved ? 0 : 1;   // reserved, notReserved
        c.i(res, 0, 1);
        if (c.rd()) p.reserved = res == 0;
    }
    c.u(s.tac, 16);
    c.u(s.cellId, 28);
    int barred = s.barred ? 0 : 1; c.i(barred, 0, 1); if (c.rd()) s.barred = barred == 0;
    int ifr = s.intraFreqReselAllowed ? 0 : 1; c.i(ifr, 0, 1); if (c.rd()) s.intraFreqReselAllowed = ifr == 0;
    c.b(s.csgIndication);
    if (hasCsgId) { uint32_t id = 0; c.u(id, 27); }
    // cellSelectionInfo
    bool hasOff = s.qRxLevMinOffset != 0;
    c.b(hasOff);
    int q = s.qRxLevMinDbm / 2; c.i(q, -70, -22); if (c.rd()) s.qRxLevMinDbm = q * 2;
    if (hasOff) c.i(s.qRxLevMinOffset, 1, 8);
    if (hasPmax) c.i(s.pMax, -30, 33);
    int rootBand = s.band > 64 ? 64 : s.band;
    c.i(rootBand, 1, 64);
    if (c.rd()) s.band = rootBand;
    int ns = (int)s.sched.size();
    c.i(ns, 1, 32);
    if (c.rd()) s.sched.assign((size_t)ns, LteSib1::Sched());
    for (auto& e : s.sched) {
        c.ev(e.periodRf, kSiPer, 7);
        int m = (int)e.sibs.size();
        c.i(m, 0, 31);
        if (c.rd()) e.sibs.assign((size_t)m, 0);
        for (int& t : e.sibs) {
            bool ex = t >= 12; c.b(ex);   // SIB-Type is extensible: sibType12-v920 and later sit in the extension
            if (ex) {                     // a normally small non-negative whole number
                bool big = false; c.b(big);
                if (big) { if (c.r) c.r->fail(); return; }
                int idx = t - 12; c.i(idx, 0, 63);
                if (c.rd()) t = idx + 12;
                continue;
            }
            int idx = t - 3; c.i(idx, 0, 15);
            if (c.rd()) t = idx + 3;
        }
        if (!c.ok()) return;
    }
    if (c.rd()) s.tdd = hasTdd;                          // the flag was read: the TDD fields below belong to the cell
    if (hasTdd) { c.i(s.sfAssign, 0, 6); c.i(s.specialSf, 0, 8); }
    c.ev(s.siWindowMs, kSiWin, 7);
    c.i(s.valueTag, 0, 31);
    if (hasNce) sib1Ext(c, s);
}

void acConfig(Coder& c, bool& barred, int& factor, int& time) {   // AC-BarringConfig: factor (4 bits), time (3 bits), special AC (5 bits)
    if (!c.rd()) { if (factor < 0) factor = barred ? 0 : 15; if (time < 0) time = 0; }
    c.i(factor, 0, 15);
    c.i(time, 0, 7);
    if (c.rd()) barred = factor < 15;
    uint32_t sp = 0; c.u(sp, 5);
}

// SIB6 (spec 17557; CarrierFreqUTRA-FDD 17584, CarrierFreqUTRA-TDD 17626). Read in full: in an SI message SIB6 has no length,
// so the rest of the message cannot be found without decoding it.
void utraFdd(Coder& c, LteUtraFdd& f) {
    bool e; c.ext(e);
    bool hasPrio = false; c.b(hasPrio);
    c.i(f.carrierFreq, 0, 16383);                       // ARFCN-ValueUTRA
    if (hasPrio) c.i(f.cellReselPrio, 0, 7); else f.cellReselPrio = -1;
    c.i(f.threshHigh, 0, 31); c.i(f.threshLow, 0, 31);  // ReselectionThreshold: raw index
    int q = 0; c.i(q, -60, -13); f.qRxLevMinDbm = 2 * q + 1;   // q-RxLevMin: field value * 2 + 1 dBm (spec field description)
    c.i(f.pMaxUtra, -50, 33); c.i(f.qQualMin, -24, 0);
    c.tail(e);
}

void utraTdd(Coder& c) {                                // counted only: read to reach what follows
    bool e; c.ext(e);
    bool hasPrio = false; c.b(hasPrio);
    c.skipI(0, 16383); if (hasPrio) c.skipI(0, 7);
    c.skipI(0, 31); c.skipI(0, 31); c.skipI(-60, -13); c.skipI(-50, 33);
    c.tail(e);
}

void sib6(Coder& c, LteSib6& s) {
    bool e; c.ext(e);
    bool hasFdd = false, hasTdd = false, hasSf = false;
    c.b(hasFdd); c.b(hasTdd); c.b(hasSf);
    if (hasFdd) {
        int n = 1; c.i(n, 1, 16);                        // SIZE (1..maxUTRA-FDD-Carrier)
        s.fdd.assign((size_t)n, LteUtraFdd());
        for (LteUtraFdd& f : s.fdd) utraFdd(c, f);
    }
    if (hasTdd) {
        int n = 1; c.i(n, 1, 16);
        s.tdd = n;
        for (int k = 0; k < n && c.ok(); k++) utraTdd(c);
    }
    c.i(s.tReselUtraSec, 0, 7);                          // T-Reselection, seconds
    if (hasSf) { c.i(s.sfMedium, 0, 3); c.i(s.sfHigh, 0, 3); }
    c.tail(e);
}

void sib2(Coder& c, LteSib2& s) {
    bool e; c.ext(e);
    bool hasAc = s.acBarring, hasMbsfn = s.mbsfnConfigs > 0;
    c.b(hasAc); c.b(hasMbsfn);
    if (hasAc) {
        bool hs = s.acSignallingBarred, hd = s.acDataBarred;
        c.b(hs); c.b(hd);   // the preamble comes before the first component
        c.b(s.acEmergencyBarred);
        if (hs) acConfig(c, s.acSignallingBarred, s.acSigFactor, s.acSigTime);
        if (hd) acConfig(c, s.acDataBarred, s.acDataFactor, s.acDataTime);
        if (c.rd()) s.acBarring = true;
    }
    // radioResourceConfigCommon
    bool eR; c.ext(eR);
    {   // rach-ConfigCommon
        bool eRach; c.ext(eRach);
        bool hasGA = false; c.b(hasGA);
        c.ev(s.numRaPreambles, kPreambles, 16);
        if (hasGA) { bool eg; c.ext(eg); c.skipI(0, 14); c.skipI(0, 3); c.skipI(0, 7); c.tail(eg); }
        c.skipI(0, 3, 1); c.skipI(0, 15, 10);
        c.ev(s.preambleTransMax, kTransMax, 11);
        c.ev(s.raRespWindow, kRaWin, 8);
        c.skipI(0, 7, 3);
        c.skipI(1, 8, 4);
        c.tail(eRach);
    }
    c.ev(s.modPeriodCoeff, kModCoeff, 4);
    c.ev(s.pagingCycleRf, kPagCycle, 4); c.skipI(0, 7, 2);
    c.i(s.rootSeqIndex, 0, 837);
    c.i(s.prachConfigIndex, 0, 63); c.b(s.highSpeed); c.skipI(0, 15, 12); c.i(s.prachFreqOffset, 0, 94);
    c.i(s.refSignalPowerDbm, -60, 50); c.i(s.pb, 0, 3);
    c.skipI(1, 4, 1); c.skipI(0, 1); c.skipI(0, 98, 4); c.b(s.enable64qam);
    c.skipB(); c.skipI(0, 29); c.skipB(); c.skipI(0, 7);
    c.skipI(0, 2, 1); c.skipI(0, 98, 2); c.skipI(0, 7); c.i(s.n1PucchAn, 0, 2047);
    {   // soundingRS-UL-ConfigCommon
        int ch = 0; c.i(ch, 0, 1);
        if (ch == 1) { bool mx = false; c.b(mx); c.skipI(0, 7); c.skipI(0, 15); c.skipB(); }
    }
    c.i(s.p0NominalPusch, -126, 24); c.i(s.alpha, 0, 7); c.i(s.p0NominalPucch, -127, -96);
    c.skipI(0, 2, 1); c.skipI(0, 2, 1); c.skipI(0, 3, 1); c.skipI(0, 2, 1); c.skipI(0, 2, 1);
    c.skipI(-1, 6, 4);
    c.skipI(0, 1);
    c.tail(eR);
    // ue-TimersAndConstants
    bool eT; c.ext(eT);
    c.ev(s.t300, kT300, 8); c.ev(s.t301, kT300, 8); c.ev(s.t310, kT310, 7); c.ev(s.n310, kN310, 8); c.ev(s.t311, kT311, 7); c.ev(s.n311, kN311, 8);
    c.tail(eT);
    // freqInfo
    bool hasUl = s.ulEarfcn >= 0, hasBw = s.ulBwRb > 0;
    c.b(hasUl); c.b(hasBw);
    if (hasUl) { uint32_t v = (uint32_t)std::max(0, s.ulEarfcn); c.u(v, 16); if (c.rd()) s.ulEarfcn = (int)v; }
    if (hasBw) c.ev(s.ulBwRb, kRb, 6);
    c.i(s.addSpectrumEmission, 1, 32);
    if (hasMbsfn) {
        int n = std::max(1, s.mbsfnConfigs); c.i(n, 1, 8);
        if (c.rd()) s.mbsfnConfigs = n;
        for (int k = 0; k < n; k++) { c.skipI(0, 5); c.skipI(0, 7); int ch = 0; c.i(ch, 0, 1); uint32_t a = 0; c.u(a, ch ? 24 : 6); }
    }
    c.ev(s.timeAlignMs, kTa, 8);
    if (c.rd()) s.extended = e;
    c.tail(e);
}

void sib3(Coder& c, LteSib3& s) {
    bool e; c.ext(e);
    bool hasSpeed = false; c.b(hasSpeed);
    c.ev(s.qHystDb, kQHyst, 16);
    if (hasSpeed) { c.skipI(0, 7); c.skipI(0, 7); c.skipI(1, 16, 1); c.skipI(1, 16, 1); c.skipI(0, 3); c.skipI(0, 3); }
    bool hasNis = s.sNonIntraSearch >= 0; c.b(hasNis);
    if (hasNis) { int v = s.sNonIntraSearch / 2; c.i(v, 0, 31); if (c.rd()) s.sNonIntraSearch = v * 2; }
    { int v = s.threshServingLow / 2; c.i(v, 0, 31); if (c.rd()) s.threshServingLow = v * 2; }
    c.i(s.priority, 0, 7);
    bool hasPmax = false, hasIs = s.sIntraSearch >= 0, hasMbw = false, hasSf = false;
    c.b(hasPmax); c.b(hasIs); c.b(hasMbw); c.b(hasSf);
    { int q = s.qRxLevMinDbm / 2; c.i(q, -70, -22); if (c.rd()) s.qRxLevMinDbm = q * 2; }
    if (hasPmax) c.skipI(-30, 33);
    if (hasIs) { int v = s.sIntraSearch / 2; c.i(v, 0, 31); if (c.rd()) s.sIntraSearch = v * 2; }
    if (hasMbw) c.skipI(0, 5);
    c.skipB(); uint32_t ncc = 0; c.u(ncc, 2);
    c.i(s.tReselSec, 0, 7);
    if (hasSf) { c.skipI(0, 3); c.skipI(0, 3); }
    c.tail(e);
}

void physRange(Coder& c, std::pair<int, int>& r) {
    static const int kR[16] = {4, 8, 12, 16, 24, 32, 48, 64, 84, 96, 128, 168, 252, 504, 0, 0};
    bool hasR = r.second > 1; c.b(hasR);
    c.i(r.first, 0, 503);
    if (hasR) c.ev(r.second, kR, 16); else if (c.rd()) r.second = 1;
}

void sib4(Coder& c, LteSib4& s) {
    bool e; c.ext(e);
    bool hn = !s.neigh.empty(), hb = !s.black.empty(), hc = false;
    c.b(hn); c.b(hb); c.b(hc);
    if (hn) {
        int n = (int)s.neigh.size(); c.i(n, 1, 16);
        if (c.rd()) s.neigh.assign((size_t)n, LteNeigh());
        for (auto& x : s.neigh) {
            bool ex; c.ext(ex);
            c.i(x.pci, 0, 503);
            int q = qOffsetIdx(x.qOffsetDb); c.i(q, 0, 30); if (c.rd()) x.qOffsetDb = qOffsetDb(q);
            c.tail(ex);
        }
    }
    if (hb) {
        int n = (int)s.black.size(); c.i(n, 1, 16);
        if (c.rd()) s.black.assign((size_t)n, {0, 1});
        for (auto& x : s.black) physRange(c, x);
    }
    if (hc) { std::pair<int, int> t; physRange(c, t); }
    c.tail(e);
}

void sib5(Coder& c, LteSib5& s) {
    bool e; c.ext(e);
    int n = (int)s.freqs.size(); c.i(n, 1, 8);
    if (c.rd()) s.freqs.assign((size_t)n, LteSib5Freq());
    for (auto& f : s.freqs) {
        bool ex; c.ext(ex);
        bool hPmax = false, hSf = false, hPrio = f.priority >= 0, hQo = f.qOffsetFreqDb != 0, hN = !f.neigh.empty(), hB = false;
        c.b(hPmax); c.b(hSf); c.b(hPrio); c.b(hQo); c.b(hN); c.b(hB);
        uint32_t ear = (uint32_t)f.earfcn; c.u(ear, 16); if (c.rd()) f.earfcn = (int)ear;
        { int q = f.qRxLevMinDbm / 2; c.i(q, -70, -22); if (c.rd()) f.qRxLevMinDbm = q * 2; }
        if (hPmax) c.skipI(-30, 33);
        c.skipI(0, 7);
        if (hSf) { c.skipI(0, 3); c.skipI(0, 3); }
        { int v = f.threshHigh / 2; c.i(v, 0, 31); if (c.rd()) f.threshHigh = v * 2; }
        { int v = f.threshLow / 2; c.i(v, 0, 31); if (c.rd()) f.threshLow = v * 2; }
        c.ev(f.bwRb, kRb, 6);
        c.skipB();
        if (hPrio) c.i(f.priority, 0, 7);
        uint32_t ncc = 0; c.u(ncc, 2);
        if (hQo) { int q = qOffsetIdx(f.qOffsetFreqDb); c.i(q, 0, 30); if (c.rd()) f.qOffsetFreqDb = qOffsetDb(q); }
        if (hN) {
            int m = (int)f.neigh.size(); c.i(m, 1, 16);
            if (c.rd()) f.neigh.assign((size_t)m, LteNeigh());
            for (auto& x : f.neigh) { c.i(x.pci, 0, 503); int q = qOffsetIdx(x.qOffsetDb); c.i(q, 0, 30); if (c.rd()) x.qOffsetDb = qOffsetDb(q); }
        }
        if (hB) { int m = 1; c.i(m, 1, 16); for (int k = 0; k < m; k++) { std::pair<int, int> t; physRange(c, t); } }
        c.tail(ex);
        if (!c.ok()) return;
    }
    c.tail(e);
}

// UPER length determinant of an unconstrained OCTET STRING (lengths under 16384, as in system information)
size_t octetLen(BitReader& r) {
    size_t len = r.u(8);
    if (len & 0x80) {
        if (len & 0x40) { r.fail(); return 0; }
        len = ((len & 0x3f) << 8) | r.u(8);
    }
    return len;
}
void putOctetLen(BitWriter& w, size_t n) {
    if (n < 128) w.u((uint32_t)n, 8); else w.u((uint32_t)(0x8000 | n), 16);
}
void readOctets(BitReader& r, std::vector<uint8_t>& out, size_t n) {
    out.clear();
    for (size_t i = 0; i < n && r.ok(); i++) out.push_back((uint8_t)r.u(8));
}

void sib9Read(BitReader& r, std::string& name) {
    const bool ext = r.bit();
    if (r.bit()) {                         // hnb-Name OCTET STRING (SIZE (1..48))
        const int n = r.range(1, 48);
        for (int i = 0; i < n && r.ok(); i++) name.push_back((char)r.u(8));
    }
    if (ext) r.skipExtensions();
}

void sib10Read(BitReader& r, LteWarnSeg& w) {
    const bool ext = r.bit();
    const bool hasDummy = r.bit();
    w.sib = 10;
    w.messageId = r.u(16); w.serial = r.u(16); w.warningType = r.u(16);
    if (hasDummy) r.skip(400);             // the former warningSecurityInfo
    if (ext) r.skipExtensions();
}

// SIB11's lateNonCriticalExtension follows the extension marker; SIB12's sits in the root (36.331)
void sib11or12Read(BitReader& r, LteWarnSeg& w, int sib) {
    const bool ext = r.bit();
    const bool hasDcs = r.bit();
    const bool hasLate = sib == 12 ? r.bit() : false;
    w.sib = sib;
    w.messageId = r.u(16); w.serial = r.u(16);
    w.last = r.bit();
    w.segment = (int)r.u(6);
    const size_t n = octetLen(r);
    readOctets(r, w.data, n);
    if (hasDcs) w.dcs = (int)r.u(8);
    if (hasLate) r.skip(octetLen(r) * 8);
    if (ext) r.skipExtensions();
}

// SystemInformationBlockType13-r9 (36.331, spec line 18117): mbsfn-AreaInfoList-r9 (1..8 entries), notificationConfig-r9, the
// lateNonCriticalExtension and later additions. MBSFN-AreaInfo-r9 (spec line 37344) has an extension marker; its mcch-Config-r9 has none.
void sib13Read(BitReader& r, LteSib13& s) {
    const bool ext = r.bit();
    const bool hasLate = r.bit();
    const int n = r.range(1, 8);
    static const int kSig[4] = {2, 7, 13, 19};
    for (int i = 0; i < n && r.ok(); i++) {
        LteMbsfnArea a;
        const bool aext = r.bit();
        a.areaId = r.range(0, 255);
        a.nonMbsfnSymbols = r.bit() ? 2 : 1;
        a.notificationIndicator = r.range(0, 7);
        a.mcchRepetitionRf = 32 << r.range(0, 3);
        a.mcchOffset = r.range(0, 10);
        a.mcchModificationRf = 512 << r.range(0, 1);
        a.sfAllocInfo = (int)r.u(6);
        a.signallingMcs = kSig[r.range(0, 3)];
        if (aext) r.skipExtensions();
        s.areas.push_back(a);
    }
    s.notificationRepetition = r.bit() ? 4 : 2;
    s.notificationOffset = r.range(0, 10);
    s.notificationSfIndex = r.range(1, 6);
    if (hasLate) r.skip(octetLen(r) * 8);
    if (ext) r.skipExtensions();
}

void sib16Read(BitReader& r, LteSib16& s) {
    const bool ext = r.bit();
    const bool hasTime = r.bit();
    const bool hasLate = r.bit();
    if (hasTime) {
        const bool hasDst = r.bit(), hasLeap = r.bit(), hasOff = r.bit();
        s.hasTime = true;
        const uint64_t hi = r.u(7);
        s.timeUtc = (hi << 32) | r.u(32);
        if (hasDst) s.dst = (int)r.u(2);
        if (hasLeap) s.leapSeconds = r.range(-127, 128);
        if (hasOff) s.localOffsetQh = r.range(-63, 64);
    }
    if (hasLate) r.skip(octetLen(r) * 8);
    if (ext) r.skipExtensions();
}

void sib10Write(BitWriter& w, const LteWarnSeg& s) {
    w.bit(0); w.bit(0);
    w.u(s.messageId, 16); w.u(s.serial, 16); w.u(s.warningType, 16);
}

void sib11or12Write(BitWriter& w, const LteWarnSeg& s) {
    w.bit(0);
    w.bit(s.dcs >= 0);
    if (s.sib == 12) w.bit(0);
    w.u(s.messageId, 16); w.u(s.serial, 16);
    w.bit(s.last); w.u((uint32_t)s.segment, 6);
    putOctetLen(w, s.data.size());
    for (uint8_t b : s.data) w.u(b, 8);
    if (s.dcs >= 0) w.u((uint32_t)s.dcs, 8);
}

void sib16Write(BitWriter& w, const LteSib16& s) {
    w.bit(0); w.bit(s.hasTime); w.bit(0);
    if (!s.hasTime) return;
    w.bit(s.dst >= 0); w.bit(s.leapSeconds > -128); w.bit(s.localOffsetQh > -64);
    w.u((uint32_t)(s.timeUtc >> 32), 7); w.u((uint32_t)s.timeUtc, 32);
    if (s.dst >= 0) w.u((uint32_t)s.dst, 2);
    if (s.leapSeconds > -128) w.range(s.leapSeconds, -127, 128);
    if (s.localOffsetQh > -64) w.range(s.localOffsetQh, -63, 64);
}

// a CHOICE alternative after the extension marker: normally small index, then the value as an open type (whole octets)
void putOpenAlt(BitWriter& w, int index, BitWriter& inner) {
    inner.padOctet();
    w.bit(1);
    w.bit(0); w.u((uint32_t)index, 6);
    putOctetLen(w, inner.bits().size() / 8);
    for (int b : inner.bits()) w.bit(b != 0);
}

// SIB7 (36.331 SystemInformationBlockType7 and CarrierFreqsInfoListGERAN / CarrierFreqsInfoGERAN / CarrierFreqsGERAN, spec ASN.1 at
// 17700-17720 and 27029-27045). The extension tails are skipped with the group or the SIB; the speed scale factors and the
// ncc-Permitted / threshX values are read past and not kept. The field values are the unit ones of the spec: T-reselection in seconds,
// q-RxLevMin in dBm = 2 x value - 115 (SIB7 field descriptions).
void sib7Read(BitReader& r, LteSib7& s) {
    const bool ext = r.bit();
    const bool hasSf = r.bit(), hasList = r.bit();
    s.tReselGeran = r.range(0, 7);    // T-Reselection INTEGER (0..7)
    if (hasSf) { r.u(2); r.u(2); }     // SpeedStateScaleFactors: sf-Medium, sf-High (4 values each)
    if (hasList) {
        const int n = r.range(1, 16);  // SIZE (1..maxGNFG), maxGNFG = 16
        s.groups.assign(r.ok() ? (size_t)n : 0, LteGeranGroup());
        for (auto& g : s.groups) {
            if (!r.ok()) break;
            const bool gext = r.bit();      // CarrierFreqsInfoGERAN extension marker
            g.startArfcn = (int)r.u(10);    // ARFCN-ValueGERAN 0..1023
            g.band = (int)r.u(1);           // BandIndicatorGERAN {dcs1800, pcs1900}
            g.arfcns.push_back(g.startArfcn);
            const uint32_t alt = r.u(2);    // followingARFCNs: 0 explicit list, 1 equally spaced, 2 bitmap
            if (alt == 0) {
                const int m = r.range(0, 31);            // SIZE (0..31)
                for (int k = 0; k < m && r.ok(); k++) g.arfcns.push_back((int)r.u(10));
            } else if (alt == 1) {
                const int d = r.range(1, 8);             // arfcn-Spacing INTEGER (1..8)
                const int m = r.range(0, 31);            // numberOfFollowingARFCNs INTEGER (0..31)
                for (int k = 1; k <= m; k++) g.arfcns.push_back((g.startArfcn + k * d) % 1024);
            } else if (alt == 2) {
                const int oct = r.range(1, 16);          // OCTET STRING SIZE (1..16)
                for (int j = 0; j < oct && r.ok(); j++) {
                    const uint32_t by = r.u(8);
                    for (int b = 7; b >= 0; b--)         // the leading bit of an octet is the lowest offset
                        if ((by >> b) & 1) g.arfcns.push_back((g.startArfcn + j * 8 + (7 - b) + 1) % 1024);
                }
            } else {
                r.fail();
            }
            // commonInfo: cellReselectionPriority and p-MaxGERAN are optional and come first as presence bits
            const bool hasPrio = r.bit(), hasPmax = r.bit();
            if (hasPrio) g.cellReselPrio = (int)r.u(3);
            r.u(8);                                      // ncc-Permitted BIT STRING (SIZE 8)
            g.qRxLevMinDbm = (int)r.u(6) * 2 - 115;     // q-RxLevMin INTEGER (0..45)
            if (hasPmax) r.u(6);                         // p-MaxGERAN INTEGER (0..39)
            r.u(5); r.u(5);                              // threshX-High, threshX-Low ReselectionThreshold (0..31)
            if (gext) r.skipExtensions();
        }
    }
    if (ext) r.skipExtensions();
}

// SIB14 (36.331 SystemInformationBlockType14-r11, spec line 18144). The eab-PerRSRP-r15 addition is read; any other addition is skipped.
void eabConfigRead(BitReader& r, LteEabConfig& e) {
    e.category = r.range(0, 2);       // ENUMERATED {a, b, c}
    e.barring = (int)r.u(10);         // BIT STRING (SIZE (10)), AC 0 leftmost
}

void sib14Read(BitReader& r, LteSib14& s) {
    const bool ext = r.bit();
    const bool hasParam = r.bit(), hasLate = r.bit();
    if (hasParam) {
        if (!r.bit()) {                // CHOICE index 0: eab-Common
            s.hasCommon = true;
            eabConfigRead(r, s.common);
        } else {                       // CHOICE index 1: eab-PerPLMN-List, SIZE (1..maxPLMN-r11), maxPLMN-r11 = 6
            s.hasPerPlmn = true;
            const int n = r.range(1, 6);
            s.perPlmn.assign(r.ok() ? (size_t)n : 0, LteEabPlmn());
            for (auto& p : s.perPlmn) {
                if (!r.ok()) break;
                p.present = r.bit();   // eab-Config OPTIONAL in EAB-ConfigPLMN-r11
                if (p.present) eabConfigRead(r, p.cfg);
            }
        }
    }
    if (hasLate) { const size_t len = octetLen(r); r.skip(len * 8); }
    if (ext) {                         // extension additions: normally small length, presence bitmap, one open type per present addition
        if (r.bit()) r.fail();
        const int n = (int)r.u(6) + 1;
        std::vector<bool> pres((size_t)n);
        for (int i = 0; i < n; i++) pres[(size_t)i] = r.bit();
        for (int i = 0; i < n && r.ok(); i++) {
            if (!pres[(size_t)i]) continue;
            const size_t len = octetLen(r);
            const size_t start = r.pos();
            if (i == 0 && len > 0 && r.bit()) s.perRsrp = (int)r.u(2);   // eab-PerRSRP-r15: ENUMERATED {thresh0..thresh3}
            const size_t used = r.pos() - start;
            if (used < len * 8) r.skip(len * 8 - used);
        }
    }
}

} // namespace

bool lteParseBcch(const Bits& msg, LteBcch& out) {
    out = LteBcch();
    BitReader r(msg);
    Coder c; c.r = &r;
    if (r.bit()) return false;            // messageClassExtension
    if (r.bit()) {                         // c1: systemInformationBlockType1
        out.isSib1 = true;
        sib1(c, out.sib1);
        return r.ok() && !out.sib1.plmns.empty();
    }
    if (r.bit()) return false;             // criticalExtensionsFuture
    const bool nce = r.bit(); (void)nce;
    const int n = r.range(1, 32);
    for (int k = 0; k < n && r.ok(); k++) {
        if (r.bit()) {                     // after the marker: sib12-v920, sib13-v920, sib14, sib15, sib16-v1130, ... each an open type
            if (r.bit()) { r.fail(); break; }
            const int idx = (int)r.u(6);
            const size_t len = octetLen(r);
            if (!r.ok()) break;
            const size_t start = r.pos();
            static const int kExt[] = {12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 24, 25, 26};
            const int sib = idx < (int)(sizeof kExt / sizeof kExt[0]) ? kExt[idx] : 99;
            out.sibsSeen.push_back(sib);
            BitReader in(msg, start);
            if (sib == 12) {
                LteWarnSeg w;
                sib11or12Read(in, w, 12);
                if (in.ok() && in.pos() <= start + len * 8) out.warn.push_back(std::move(w));
            } else if (sib == 13) {
                LteSib13 t;
                sib13Read(in, t);
                if (in.ok() && in.pos() <= start + len * 8) { out.sib13 = t; out.has13 = true; }
            } else if (sib == 14) {
                LteSib14 t;
                sib14Read(in, t);
                if (in.ok() && in.pos() <= start + len * 8) { out.sib14 = t; out.has14 = true; }
            } else if (sib == 16) {
                LteSib16 t;
                sib16Read(in, t);
                if (in.ok() && in.pos() <= start + len * 8) { out.sib16 = t; out.has16 = true; }
            }
            r.skip(len * 8);
            continue;
        }
        const int t = (int)r.u(4) + 2;     // 0 = SIB2 .. 9 = SIB11
        out.sibsSeen.push_back(t);
        if (t == 2) { sib2(c, out.sib2); out.has2 = r.ok(); }
        else if (t == 3) { sib3(c, out.sib3); out.has3 = r.ok(); }
        else if (t == 4) { sib4(c, out.sib4); out.has4 = r.ok(); }
        else if (t == 5) { sib5(c, out.sib5); out.has5 = r.ok(); }
        else if (t == 7) { sib7Read(r, out.sib7); out.has7 = r.ok(); }
        else if (t == 9) { sib9Read(r, out.hnbName); out.has9 = r.ok(); }
        else if (t == 10) { LteWarnSeg w; sib10Read(r, w); if (r.ok()) out.warn.push_back(std::move(w)); }
        else if (t == 11) { LteWarnSeg w; sib11or12Read(r, w, 11); if (r.ok()) out.warn.push_back(std::move(w)); }
        else if (t == 6) { sib6(c, out.sib6); out.has6 = r.ok(); }
        else break;                        // SIB7 and SIB8 are not read (the rest of the message cannot be found without them)
    }
    return !out.sibsSeen.empty();
}

Bits lteEncodeSib1(const LteSib1& s0) {
    LteSib1 s = s0;
    BitWriter w;
    Coder c; c.w = &w;
    w.bit(0); w.bit(1);
    sib1(c, s);
    w.padOctet();
    return w.bits();
}

Bits lteEncodeSi(const LteSib2* s2, const LteSib3* s3, const LteSib4* s4, const LteSib5* s5) {
    BitWriter w;
    Coder c; c.w = &w;
    w.bit(0); w.bit(0); w.bit(0); w.bit(0);
    const int n = (s2 ? 1 : 0) + (s3 ? 1 : 0) + (s4 ? 1 : 0) + (s5 ? 1 : 0);
    w.range(std::max(1, n), 1, 32);
    if (s2) { w.bit(0); w.u(0, 4); LteSib2 t = *s2; sib2(c, t); }
    if (s3) { w.bit(0); w.u(1, 4); LteSib3 t = *s3; sib3(c, t); }
    if (s4) { w.bit(0); w.u(2, 4); LteSib4 t = *s4; sib4(c, t); }
    if (s5) { w.bit(0); w.u(3, 4); LteSib5 t = *s5; sib5(c, t); }
    w.padOctet();
    return w.bits();
}

Bits lteEncodeSiWarn(const std::vector<LteWarnSeg>& warn, const LteSib16* s16, const std::string& hnb) {
    BitWriter w;
    w.bit(0); w.bit(0); w.bit(0); w.bit(0);
    const int n = (int)warn.size() + (s16 ? 1 : 0) + (hnb.empty() ? 0 : 1);
    w.range(std::max(1, n), 1, 32);
    if (!hnb.empty()) {
        w.bit(0); w.u(7, 4);
        w.bit(0); w.bit(1);
        w.range((int)hnb.size(), 1, 48);
        for (char ch : hnb) w.u((uint8_t)ch, 8);
    }
    for (const auto& s : warn) {
        if (s.sib == 12) { BitWriter in; sib11or12Write(in, s); putOpenAlt(w, 0, in); }
        else if (s.sib == 10) { w.bit(0); w.u(8, 4); sib10Write(w, s); }
        else { w.bit(0); w.u(9, 4); sib11or12Write(w, s); }
    }
    if (s16) { BitWriter in; sib16Write(in, *s16); putOpenAlt(w, 4, in); }
    w.padOctet();
    return w.bits();
}

} // namespace dect2::cell
