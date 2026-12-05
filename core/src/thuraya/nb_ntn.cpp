// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/thuraya/nb_ntn.h"
#include "dect2/dsp/fftutil.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <mutex>

namespace dect2::nbntn {

std::vector<uint8_t> gold(uint32_t cinit, int len) {
    constexpr int Nc = 1600;
    const int n = Nc + len + 31;
    std::vector<uint8_t> x1((size_t)n, 0), x2((size_t)n, 0);
    x1[0] = 1;
    for (int i = 0; i < 31; i++) x2[(size_t)i] = (uint8_t)((cinit >> i) & 1);
    for (int i = 0; i + 31 < n; i++) {
        x1[(size_t)i + 31] = (uint8_t)((x1[(size_t)i + 3] + x1[(size_t)i]) & 1);
        x2[(size_t)i + 31] = (uint8_t)((x2[(size_t)i + 3] + x2[(size_t)i + 2] + x2[(size_t)i + 1] + x2[(size_t)i]) & 1);
    }
    std::vector<uint8_t> c((size_t)len);
    for (int i = 0; i < len; i++) c[(size_t)i] = (uint8_t)((x1[(size_t)(i + Nc)] + x2[(size_t)(i + Nc)]) & 1);
    return c;
}

bool npbchDataRe(int l, int k, int cellId) {
    if (l < 3 || l > 13 || k < 0 || k > 11) return false;
    const bool refSym = (l >= 4 && l <= 8) || l >= 11;
    return !(refSym && k % 3 == cellId % 3);
}

// port 2000: l' = N - 2 (5) with v = 0, l' = N - 1 (6) with v = 3, in both slots; port 2001 the other way round (v = 3, then 0);
// k = 6m + (v + v_shift) mod 6, m = 0, 1. Both ports send the same sequence values.
bool nrsRePort(int l, int k, int cellId, int port) {
    const int ls = l % 7;
    if (ls != 5 && ls != 6) return false;
    const int v = (ls == 5) == (port == 0) ? 0 : 3, off = (v + cellId % 6) % 6;
    return k % 6 == off;
}
bool nrsRe(int l, int k, int cellId) { return nrsRePort(l, k, cellId, 0); }

std::complex<float> nrsValue(int l, int k, int cellId, int subframe) {
    const int ns = 2 * subframe + l / 7, ls = l % 7, m = k / 6, mp = m + 110 - 1;   // m' = m + N_RB^max,DL - 1
    const uint32_t cinit = (uint32_t)((1u << 10) * (uint32_t)(7 * (ns + 1) + ls + 1) * (uint32_t)(2 * cellId + 1) + (uint32_t)(2 * cellId) + 1u);
    const auto c = gold(cinit, 2 * mp + 2);
    const float s = 0.70710678f;
    return {s * (1 - 2 * c[(size_t)(2 * mp)]), s * (1 - 2 * c[(size_t)(2 * mp + 1)])};
}

std::array<std::complex<float>, 100> npbchTheta(int cellId, int nf) {
    const int f8 = ((nf % 8) + 8) % 8 + 1;
    const uint32_t cinit = (uint32_t)(cellId + 1) * (uint32_t)(f8 * f8 * f8) * (1u << 9) + (uint32_t)cellId;
    const auto c = gold(cinit, 200);
    std::array<std::complex<float>, 100> t{};
    for (int i = 0; i < 100; i++) {
        const int a = c[(size_t)(2 * i)], b = c[(size_t)(2 * i + 1)];
        t[(size_t)i] = b == 0 ? std::complex<float>(a ? -1.f : 1.f, 0.f) : std::complex<float>(0.f, a ? -1.f : 1.f);
    }
    return t;
}

namespace {
constexpr int kA = 34, kK = 50, kE = 1600;
constexpr uint32_t kG[3] = {0133, 0171, 0165};
constexpr int kPerm[32] = {1, 17, 9, 25, 5, 21, 13, 29, 3, 19, 11, 27, 7, 23, 15, 31, 0, 16, 8, 24, 4, 20, 12, 28, 2, 18, 10, 26, 6, 22, 14, 30};

uint32_t crc(const std::vector<uint8_t>& a, size_t n, uint32_t poly, int bits) {
    uint32_t r = 0;
    const uint32_t top = 1u << (bits - 1), msk = (bits == 32) ? 0xFFFFFFFFu : ((1u << bits) - 1);
    for (size_t i = 0; i < n; i++) {
        const bool fb = ((r & top) != 0) ^ ((a[i] & 1) != 0);
        r = (r << 1) & msk;
        if (fb) r ^= poly;
    }
    return r;
}
uint16_t crc16(const std::vector<uint8_t>& a) { return (uint16_t)crc(a, a.size(), 0x1021, 16); }

uint16_t portMask(int ports) { return ports == 2 ? 0xFFFF : ports == 4 ? 0x5555 : 0x0000; }

std::vector<uint8_t> tbcc(const std::vector<uint8_t>& c) {   // 3 x K coded bits, stream-major (d0 then d1 then d2)
    const int K = (int)c.size();
    std::vector<uint8_t> d(3 * (size_t)K);
    for (int k = 0; k < K; k++) {
        uint32_t r = 0;
        for (int i = 0; i <= 6; i++) r |= (uint32_t)c[(size_t)((k - i + 7 * K) % K)] << (6 - i);
        for (int s = 0; s < 3; s++) d[(size_t)(s * K + k)] = (uint8_t)(__builtin_popcount(r & kG[s]) & 1);
    }
    return d;
}

// e index (0 .. E-1) -> coded bit index (stream * K + k), from the sub-block interleaver and the circular buffer (36.212 5.1.4.2)
std::vector<int> rateMap(int K, int E) {
    const int C = 32, R = (K + C - 1) / C, ND = R * C - K;
    std::vector<int> v;   // the circular buffer, -1 = dummy
    for (int s = 0; s < 3; s++)
        for (int j = 0; j < C; j++)
            for (int r = 0; r < R; r++) {
                const int y = r * C + kPerm[j];
                v.push_back(y < ND ? -1 : s * K + (y - ND));
            }
    std::vector<int> e;
    for (size_t j = 0; (int)e.size() < E; j++)
        if (v[j % v.size()] >= 0) e.push_back(v[j % v.size()]);
    return e;
}
const std::vector<int>& mibMap() { static const std::vector<int> m = rateMap(kK, kE); return m; }

std::vector<uint8_t> rateMatch(const std::vector<uint8_t>& c, int E) {
    const auto d = tbcc(c);
    const auto m = rateMap((int)c.size(), E);
    std::vector<uint8_t> e((size_t)E);
    for (int i = 0; i < E; i++) e[(size_t)i] = d[(size_t)m[(size_t)i]];
    return e;
}

// wrap-around Viterbi on the summed soft values of the 3 x K coded bits: three passes, the middle one kept; state = the last six inputs
std::vector<uint8_t> viterbi(const std::vector<float>& L, int K) {
    constexpr int NS = 64;
    const int steps = 3 * K;
    std::vector<float> pm(NS, 0.f), nm(NS);
    std::vector<uint8_t> from((size_t)steps * NS);
    for (int t = 0; t < steps; t++) {
        const int k = t % K;
        const float l0 = L[(size_t)k], l1 = L[(size_t)(K + k)], l2 = L[(size_t)(2 * K + k)];
        for (int ns = 0; ns < NS; ns++) {
            const int b = ns >> 5;
            float best = -1e30f;
            int bs = 0;
            for (int x = 0; x < 2; x++) {
                const int s = ((ns & 0x1F) << 1) | x;
                const uint32_t r = ((uint32_t)b << 6) | (uint32_t)s;
                const float mtr = pm[(size_t)s] + ((__builtin_popcount(r & kG[0]) & 1) ? -l0 : l0) + ((__builtin_popcount(r & kG[1]) & 1) ? -l1 : l1) +
                                  ((__builtin_popcount(r & kG[2]) & 1) ? -l2 : l2);
                if (mtr > best) { best = mtr; bs = s; }
            }
            nm[(size_t)ns] = best;
            from[(size_t)t * NS + (size_t)ns] = (uint8_t)bs;
        }
        const float mx = *std::max_element(nm.begin(), nm.end());
        for (int s = 0; s < NS; s++) pm[(size_t)s] = nm[(size_t)s] - mx;
    }
    int st = (int)(std::max_element(pm.begin(), pm.end()) - pm.begin());
    std::vector<uint8_t> bits((size_t)steps);
    for (int t = steps - 1; t >= 0; t--) {
        bits[(size_t)t] = (uint8_t)(st >> 5);
        st = from[(size_t)t * NS + (size_t)st];
    }
    return std::vector<uint8_t>(bits.begin() + K, bits.begin() + 2 * K);
}

float agreement(const std::vector<float>& soft, const std::vector<uint8_t>& e) {
    int n = 0, ok = 0;
    for (size_t i = 0; i < e.size() && i < soft.size(); i++) {
        if (soft[i] == 0.f) continue;
        n++;
        if ((soft[i] > 0) == (e[i] == 0)) ok++;
    }
    return n ? (float)ok / (float)n : 0.f;
}
}  // namespace

std::vector<uint8_t> npbchEncode(const std::vector<uint8_t>& mib34, int ports) {
    std::vector<uint8_t> c(mib34.begin(), mib34.begin() + kA);
    const uint16_t p = (uint16_t)(crc16(c) ^ portMask(ports));
    for (int i = 15; i >= 0; i--) c.push_back((uint8_t)((p >> i) & 1));
    return rateMatch(c, kE);
}

bool npbchDecode(const std::vector<float>& soft, std::vector<uint8_t>& mib34, int& ports, float& agree) {
    agree = 0;
    if (soft.size() < (size_t)kE) return false;
    const auto& m = mibMap();
    std::vector<float> L(3 * (size_t)kK, 0.f);
    for (int i = 0; i < kE; i++) L[(size_t)m[(size_t)i]] += soft[(size_t)i];
    const auto c = viterbi(L, kK);
    std::vector<uint8_t> a(c.begin(), c.begin() + kA);
    uint16_t rx = 0;
    for (int i = 0; i < 16; i++) rx = (uint16_t)((rx << 1) | c[(size_t)(kA + i)]);
    const uint16_t mask = (uint16_t)(rx ^ crc16(a));
    if (mask == 0x0000) ports = 1;
    else if (mask == 0xFFFF) ports = 2;
    else return false;
    agree = agreement(soft, npbchEncode(a, ports));
    mib34 = a;
    return true;
}

std::vector<uint8_t> npdschEncode(const std::vector<uint8_t>& tb, int E) {
    std::vector<uint8_t> c(tb);
    const uint32_t p = crc(c, c.size(), 0x864CFB, 24);
    for (int i = 23; i >= 0; i--) c.push_back((uint8_t)((p >> i) & 1));
    return rateMatch(c, E);
}

bool npdschDecode(const std::vector<float>& soft, int tbs, std::vector<uint8_t>& tb, float& agree) {
    agree = 0;
    const int K = tbs + 24, E = (int)soft.size();
    if (E < 3 * K / 2) return false;
    const auto m = rateMap(K, E);
    std::vector<float> L(3 * (size_t)K, 0.f);
    for (int i = 0; i < E; i++) L[(size_t)m[(size_t)i]] += soft[(size_t)i];
    const auto c = viterbi(L, K);
    if (crc(c, c.size(), 0x864CFB, 24) != 0) return false;
    tb.assign(c.begin(), c.begin() + tbs);
    agree = agreement(soft, npdschEncode(tb, E));
    return true;
}

int sib1Reps(int sched) { return sched <= 11 ? 4 << (sched % 3) : 0; }
int sib1Tbs(int sched) { static const int t[12] = {208, 208, 208, 328, 328, 328, 440, 440, 440, 680, 680, 680}; return sched >= 0 && sched <= 11 ? t[sched] : 0; }
int sib1StartFrame(int reps, int cellId) {
    if (reps == 4) return 16 * (cellId % 4);
    if (reps == 8) return 16 * (cellId % 2);
    return cellId % 2;
}
bool sib1Frame(int nf, int reps, int cellId, int& rep, int& sf) {
    if (reps <= 0) return false;
    const int period = 256 / reps, off = ((nf % 256) - sib1StartFrame(reps, cellId) + 256) % 256;
    const int inRep = off % period;
    if (inRep >= 16 || (inRep & 1)) return false;
    rep = off / period;
    sf = inRep / 2;
    return true;
}
uint32_t sib1ScramblingInit(int cellId, int nf, int rel13) {
    if (rel13)   // the general NPDSCH rule with SI-RNTI: n_RNTI 2^14 + (nf mod 2) 2^13 + floor(ns / 2) 2^9 + ID, first slot 8 (subframe 4)
        return (uint32_t)((0xFFFFu << 14) + (uint32_t)(nf % 2) * (1u << 13) + 4u * (1u << 9) + (uint32_t)cellId) & 0x7FFFFFFFu;
    return ((0xFFFFu << 15) + (uint32_t)(cellId + 1) * (uint32_t)((nf % 61) + 1)) & 0x7FFFFFFFu;   // BCCH, Release 14 on
}

bool sib1DataRe(int l, int k, int cellId, int ports, int dataStart, int crsPorts, int crsShift) {
    if (l < dataStart || l > 13 || k < 0 || k > 11) return false;
    // in-band: the LTE cell's own CRS, ports 0 .. crsPorts-1 (36.211 6.10.1.2)
    const int ll = l % 7, slot = l / 7;
    for (int p = 0; p < crsPorts; p++) {
        int v = -1;
        if (p <= 1 && (ll == 0 || ll == 4)) v = (p == 0) == (ll == 0) ? 0 : 3;
        else if (p >= 2 && ll == 1) v = p == 2 ? 3 * slot : 3 + 3 * slot;
        if (v >= 0 && k % 6 == (v + crsShift) % 6) return false;
    }
    const int ls = l % 7;
    if (ls == 5 || ls == 6) {
        if (ports >= 2) { if (k % 3 == cellId % 3) return false; }
        else if (nrsRe(l, k, cellId)) return false;
    }
    return true;
}

MibNb parseMibNb(const std::vector<uint8_t>& b) {
    size_t p = 0;
    auto take = [&](int n) { int v = 0; for (int i = 0; i < n && p < b.size(); i++) v = (v << 1) | (b[p++] & 1); return v; };
    MibNb m;
    m.sfnMsb = take(4); m.hsfnLsb = take(2); m.sib1Sched = take(4); m.valueTag = take(5); m.abEnabled = take(1) != 0;
    m.opMode = take(2); m.opInfo = take(5); m.addSib1 = take(1) != 0; m.spare = take(10);
    return m;
}

std::vector<uint8_t> buildMibNb(const MibNb& m) {
    std::vector<uint8_t> b;
    auto put = [&](int v, int n) { for (int i = n - 1; i >= 0; i--) b.push_back((uint8_t)((v >> i) & 1)); };
    put(m.sfnMsb, 4); put(m.hsfnLsb, 2); put(m.sib1Sched, 4); put(m.valueTag, 5); put(m.abEnabled ? 1 : 0, 1);
    put(m.opMode, 2); put(m.opInfo, 5); put(m.addSib1 ? 1 : 0, 1); put(m.spare, 10);
    return b;
}

std::string mibNbText(const MibNb& m) {
    static const char* raster[4] = {"-7.5 kHz", "-2.5 kHz", "+2.5 kHz", "+7.5 kHz"};
    char op[96];
    switch (m.opMode) {
        case 0: snprintf(op, sizeof op, "inside an LTE carrier (same cell ID)"); break;
        case 1: snprintf(op, sizeof op, "inside an LTE carrier (own cell ID, raster %s)", raster[(m.opInfo >> 2) & 3]); break;
        case 2: snprintf(op, sizeof op, "in an LTE guard band (raster %s)", raster[(m.opInfo >> 3) & 3]); break;
        default: snprintf(op, sizeof op, "standalone"); break;
    }
    char sib1[48];
    if (m.sib1Sched <= 11) snprintf(sib1, sizeof sib1, "SIB1 sent %d times", 4 << (m.sib1Sched % 3));
    else snprintf(sib1, sizeof sib1, "SIB1 schedule %d (reserved)", m.sib1Sched);
    char t[320];
    snprintf(t, sizeof t, "%s, %s, system information version %d, access barring %s%s%s", op, sib1, m.valueTag,
             m.abEnabled ? "ON" : "off", m.addSib1 ? ", extra SIB1 copies" : "", m.spare ? ", spare bits set (a newer release's field)" : "");
    return t;
}

namespace {
struct BitRd {
    const std::vector<uint8_t>& b; size_t p = 0; bool bad = false;
    int take(int n) { int v = 0; for (int i = 0; i < n; i++) { if (p >= b.size()) { bad = true; return v; } v = (v << 1) | (b[p++] & 1); } return v; }
};
}  // namespace

bool parseSib1Nb(const std::vector<uint8_t>& b, Sib1Nb& s) {
    BitRd r{b};
    if (r.take(1) != 0 || r.take(1) != 1) return false;   // BCCH-DL-SCH-MessageType-NB: c1, systemInformationBlockType1-r13
    const int opt = r.take(10);
    s.hasPMax = (opt >> 9) & 1;
    s.hsfnMsb = r.take(8);
    const int n = r.take(3) + 1;
    if (n > 6) return false;
    s.plmns.clear();
    for (int i = 0; i < n; i++) {
        const int o = r.take(1);   // attachWithoutPDN-Connectivity present
        const bool hasMcc = r.take(1) != 0;
        std::string id;
        if (hasMcc) { for (int d = 0; d < 3; d++) { const int v = r.take(4); if (v > 9) return false; id += (char)('0' + v); } }
        else id = "(same)";
        id += "-";
        const int nm = r.take(1) ? 3 : 2;
        for (int d = 0; d < nm; d++) { const int v = r.take(4); if (v > 9) return false; id += (char)('0' + v); }
        if (r.take(1) == 0) id += " (operator use)";
        if (o) id += " (attach without PDN)";
        s.plmns.push_back(id);
    }
    s.tac = r.take(16);
    s.cellIdentity = (uint32_t)r.take(14) << 14; s.cellIdentity |= (uint32_t)r.take(14);
    s.barred = r.take(1) == 0;
    s.intraFreqResel = r.take(1) == 0;
    s.qRxLevMin = -70 + r.take(6);
    s.qQualMin = -34 + r.take(5);
    if (s.hasPMax) s.pMax = -30 + r.take(6);
    s.band = 1 + r.take(8);
    return !r.bad && s.qRxLevMin <= -22 && s.qQualMin <= -3;
}

std::vector<uint8_t> buildSib1Nb(const Sib1Nb& s, int tbs) {
    std::vector<uint8_t> b;
    auto put = [&](uint32_t v, int n) { for (int i = n - 1; i >= 0; i--) b.push_back((uint8_t)((v >> i) & 1)); };
    put(0, 1); put(1, 1);
    put(s.hasPMax ? 0x200u : 0u, 10);   // optional fields: p-Max only
    put((uint32_t)s.hsfnMsb, 8);
    put((uint32_t)(s.plmns.size() - 1), 3);
    for (const auto& p : s.plmns) {   // "MCC-MNC"
        put(0, 1); put(1, 1);
        for (int d = 0; d < 3; d++) put((uint32_t)(p[(size_t)d] - '0'), 4);
        const std::string mnc = p.substr(4);
        put(mnc.size() == 3 ? 1u : 0u, 1);
        for (char ch : mnc) put((uint32_t)(ch - '0'), 4);
        put(1, 1);   // not reserved
    }
    put((uint32_t)s.tac, 16); put(s.cellIdentity, 28); put(s.barred ? 0u : 1u, 1); put(s.intraFreqResel ? 0u : 1u, 1);
    put((uint32_t)(s.qRxLevMin + 70), 6); put((uint32_t)(s.qQualMin + 34), 5);
    if (s.hasPMax) put((uint32_t)(s.pMax + 30), 6);
    put((uint32_t)(s.band - 1), 8);
    put(0, 1); put(0, 3); put(0, 3); put(0, 3);   // schedulingInfoList: one SI, rf64, every2ndRF, no SIBs mapped (illustrative), b56; then window
    while ((int)b.size() < tbs) b.push_back(0);
    b.resize((size_t)tbs);
    return b;
}

std::string sib1NbText(const Sib1Nb& s) {
    std::string t = "network ";
    for (size_t i = 0; i < s.plmns.size(); i++) t += (i ? ", " : "") + s.plmns[i];
    char x[200];
    snprintf(x, sizeof x, "; band %d%s, tracking area %d, cell %u (eNB %u), cell %s, min level %d dBm", s.band,
             s.band == 255 ? " (satellite L-band)" : s.band == 256 ? " (satellite S-band)" : "", s.tac, s.cellIdentity, s.cellIdentity >> 8,
             s.barred ? "BARRED" : "open", 2 * s.qRxLevMin);
    t += x;
    if (s.hasPMax) { snprintf(x, sizeof x, ", phone power cap %d dBm", s.pMax); t += x; }
    return t;
}

// ---------------------------------------------------------------- reading a cell from 1.92 Msps samples
namespace {
using cf = std::complex<float>;
constexpr double kPi = 3.14159265358979323846;

// 3GPP NB-IoT / NB-NTN narrowband primary sync signal (36.211 clause 10.2.7.1): subframe 5 of every 10 ms frame, OFDM symbols 3 - 13, a
// length-11 Zadoff-Chu sequence (root 5) on subcarriers 0 - 10 with the cover code S(l). At 1.92 Msps: 128-point symbols, cyclic prefix 10
// samples for symbols 0 and 7, 9 for the others. The 12 subcarriers sit (k + 1/2) x 15 kHz from the carrier centre, k = -6 .. 5 (the half
// subcarrier, and the receiver's error, are covered by the frequency search). Returns the folded peak in units of the noise spread.
float npssSearch(const std::vector<cf>& x, double& foundHz, int& foundPos) {
    constexpr double fsN = 1.92e6;
    static std::vector<cf> tpl;
    static std::once_flag once;
    std::call_once(once, [] {
        static const int S[11] = {1, 1, 1, 1, -1, -1, 1, 1, 1, -1, 1};
        for (int l = 3; l <= 13; l++) {
            const int cp = (l == 7) ? 10 : 9;
            for (int i = -cp; i < 128; i++) {
                std::complex<double> v = 0;
                for (int n = 0; n <= 10; n++) {
                    const double zc = -kPi * 5 * n * (n + 1) / 11.0;
                    const double f = (n - 6 + 0.5) * 15e3;
                    v += (double)S[l - 3] * std::polar(1.0, zc + 2 * kPi * f * i / fsN);
                }
                tpl.push_back(cf((float)v.real(), (float)v.imag()));
            }
        }
    });
    const size_t L = tpl.size(), T = 19200;   // 10 ms
    foundHz = 0;
    if (x.size() < 4 * T) return 0;
    int N = 1;
    while ((size_t)N < x.size() + L) N <<= 1;
    Fft fft(N);
    std::vector<cf> X(x.begin(), x.end()); X.resize((size_t)N);
    fft.forward(X.data());
    float best = 0;
    for (double fo = -12000; fo <= 12000; fo += 750) {
        std::vector<cf> R((size_t)N);
        for (size_t i = 0; i < L; i++) R[i] = tpl[i] * std::polar(1.0f, (float)(2 * kPi * fo * (double)i / fsN));
        fft.forward(R.data());
        for (int i = 0; i < N; i++) R[(size_t)i] = X[(size_t)i] * std::conj(R[(size_t)i]);
        fft.inverse(R.data());
        std::vector<float> fold(T, 0.f);
        for (size_t s = 0; s + L < x.size(); s++) fold[s % T] += std::norm(R[s]);
        std::vector<float> tmp(fold);
        std::nth_element(tmp.begin(), tmp.begin() + (long)T / 2, tmp.end());
        const float med = tmp[T / 2];
        for (auto& v : tmp) v = std::fabs(v - med);
        std::nth_element(tmp.begin(), tmp.begin() + (long)T / 2, tmp.end());
        const float mad = std::max(tmp[T / 2], 1e-20f);
        const auto mx = std::max_element(fold.begin(), fold.end());
        const float pk = (*mx - med) / (1.4826f * mad);
        if (pk > best) { best = pk; foundHz = fo; foundPos = (int)(mx - fold.begin()); }
    }
    return best;
}

// The NB-IoT physical cell ID from the narrowband secondary sync signal (36.211 clause 10.2.7.2): subframe 9 of even frames, symbols 3 - 13,
// all 12 subcarriers, d(n) = b_q(n mod 128) exp(-j 2 pi theta_f n) exp(-j pi u n'(n'+1) / 131), n' = n mod 131, u = ID mod 126 + 3,
// q = ID / 126 (b_q: Hadamard rows 0, 31, 63, 127), theta_f = 33/132 x (n_f / 2 mod 4). The NPSS gives subframe 5 (sub5, samples at 1.92 Msps
// from the buffer start, modulo 10 ms) and the frequency (fHz, refined here to 25 Hz). Returns the ID (-1: none clear) and its score in
// units of the spread of the other IDs' scores.
int nsssCellId(const std::vector<cf>& x, int sub5, double& fHz, float& score) {
    constexpr double fsN = 1.92e6;
    static const int st[14] = {0, 138, 275, 412, 549, 686, 823, 960, 1098, 1235, 1372, 1509, 1646, 1783};
    static std::vector<std::complex<float>> cand;   // [id * 4 + shift][132]
    static std::once_flag once;
    std::call_once(once, [] {
        static const int hrow[4] = {0, 31, 63, 127};
        cand.resize(504 * 4 * 132);
        for (int id = 0; id < 504; id++)
            for (int sh = 0; sh < 4; sh++)
                for (int n = 0; n < 132; n++) {
                    const int u = id % 126 + 3, q = id / 126, np = n % 131, m = n % 128;
                    const int b = (__builtin_popcount((unsigned)(hrow[q] & m)) & 1) ? -1 : 1;   // Hadamard row hrow[q], column m
                    const double ph = -2 * kPi * (33.0 / 132.0) * sh * n - kPi * u * np * (np + 1) / 131.0;
                    cand[((size_t)id * 4 + (size_t)sh) * 132 + (size_t)n] = (float)b * std::polar(1.0f, (float)ph);
                }
    });
    score = 0;
    const size_t T = 19200;
    // the frequency to 25 Hz on the NPSS itself (its template: subframe 5 symbols 3 - 13)
    {
        static const int S[11] = {1, 1, 1, 1, -1, -1, 1, 1, 1, -1, 1};
        double bestE = -1, bestF = fHz;
        for (double f = fHz - 400; f <= fHz + 400; f += 25) {
            double e = 0;
            for (size_t s0 = (size_t)sub5; s0 + 1920 < x.size(); s0 += T) {
                std::complex<double> acc = 0;
                for (int l = 3; l <= 13; l++) {
                    const int cp = l == 7 ? 10 : 9;
                    for (int i = 0; i < 128; i += 2) {
                        const size_t at = s0 + (size_t)st[l] + (size_t)cp + (size_t)i;
                        std::complex<double> tv = 0;
                        for (int n = 0; n <= 10; n++)
                            tv += (double)S[l - 3] * std::polar(1.0, -kPi * 5 * n * (n + 1) / 11.0 + 2 * kPi * (n - 5.5) * 15e3 * i / fsN);
                        acc += std::complex<double>(x[at]) * std::conj(tv) * std::polar(1.0, -2 * kPi * f * (double)at / fsN);
                    }
                }
                e += std::norm(acc);
            }
            if (e > bestE) { bestE = e; bestF = f; }
        }
        fHz = bestF;
    }
    // every subframe 9: its 132 resource elements, then every ID's best shift
    std::vector<double> tot(504, 0.0);
    Fft fft(128);
    std::vector<cf> sym(128);
    int used = 0;
    for (size_t s9 = (size_t)sub5 + 4 * 1920; s9 + 1920 <= x.size(); s9 += T) {
        std::vector<std::complex<float>> r(132);
        for (int l = 3; l <= 13; l++) {
            const int cp = l == 7 ? 10 : 9;
            for (int i = 0; i < 128; i++) {
                const size_t at = s9 + (size_t)st[l] + (size_t)cp + (size_t)i;
                // the carrier's offset (absolute time, one phase across the subframe), then the half subcarrier (within the symbol)
                sym[(size_t)i] = x[at] * std::polar(1.0f, (float)(-2 * kPi * fHz * (double)at / fsN - 2 * kPi * 7500.0 * i / fsN));
            }
            fft.forward(sym.data());
            for (int k = 0; k < 12; k++) r[(size_t)(12 * (l - 3) + k)] = sym[(size_t)((k - 6 + 128) % 128)];
        }
        used++;
        for (int id = 0; id < 504; id++) {
            double bestS = 0;
            for (int sh = 0; sh < 4; sh++) {
                const std::complex<float>* d = &cand[((size_t)id * 4 + (size_t)sh) * 132];
                std::complex<float> acc = 0;
                for (int n = 0; n < 132; n++) acc += r[(size_t)n] * std::conj(d[n]);
                bestS = std::max(bestS, (double)std::norm(acc));
            }
            tot[(size_t)id] += bestS;
        }
    }
    if (used < 4) return -1;
    std::vector<double> tmp(tot);
    std::nth_element(tmp.begin(), tmp.begin() + 252, tmp.end());
    const double med = tmp[252];
    for (auto& v : tmp) v = std::fabs(v - med);
    std::nth_element(tmp.begin(), tmp.begin() + 252, tmp.end());
    const double mad = std::max(tmp[252], 1e-30);
    const int best = (int)(std::max_element(tot.begin(), tot.end()) - tot.begin());
    score = (float)((tot[(size_t)best] - med) / (1.4826 * mad));
    return score > 12 ? best : -1;
}

// The NB-IoT master information block (MIB-NB) on the NPBCH (36.211 clause 10.2.4, 36.212 clause 6.4.1): subframe 0 of every frame, 100
// QPSK symbols, one eighth of the 1600 coded bits per 8 frames, a new block every 64 frames (640 ms). The channel from port 2000's NRS
// (one antenna port assumed), then every place of the first frame in the 64-frame cycle is tried (piece and phase pattern follow from
// it); each 640 ms block in the buffer is decoded on its own. Decoded = CRC passes (1 or 2 antenna ports) and over 75 % of the hard
// decisions agree with the re-encoded block (noise: never in tests). sfn: the first frame's number when found.
// the channel of each antenna port in each slot of a subframe, from its NRS (h[port][slot])
void chanEst(const std::complex<float> g[14][12], int cellId, int subframe, int ports, std::complex<float> h[2][2]) {
    for (int p = 0; p < 2; p++) h[p][0] = h[p][1] = 0;
    for (int p = 0; p < ports; p++)
        for (int l = 5; l <= 13; l++)
            for (int k = 0; k < 12; k++)
                if (nrsRePort(l, k, cellId, p)) h[p][l / 7] += g[l][k] * std::conj(nrsValue(l, k, cellId, subframe));
}

// the data REs (in mapping order: k first, then l) equalised; with 2 ports transmit diversity (36.211 6.3.4.3): the pair r0, r1 of
// consecutive REs carries x0, x1 as r0 = h0 x0 - h1 x1*, r1 = h0 x1 + h1 x0* (over sqrt 2), so x0 = h0* r0 + h1 r1*, x1 = h0* r1 - h1 r0*
std::vector<std::complex<float>> equalise(const std::complex<float> g[14][12], const std::complex<float> h[2][2], int ports,
                                          const std::vector<std::pair<int, int>>& res) {
    auto hl = [&](int p, int l) { return h[p][0] + (h[p][1] - h[p][0]) * (float)((l - 5.5) / 7.0); };
    std::vector<std::complex<float>> d;
    d.reserve(res.size());
    if (ports < 2) {
        for (auto [l, k] : res) d.push_back(g[l][k] * std::conj(hl(0, l)));
        return d;
    }
    for (size_t i = 0; i + 1 < res.size(); i += 2) {
        const auto [l0, k0] = res[i];
        const auto [l1, k1] = res[i + 1];
        const std::complex<float> h0 = hl(0, l0), h1 = hl(1, l0), r0 = g[l0][k0], r1 = g[l1][k1];
        d.push_back(std::conj(h0) * r0 + h1 * std::conj(r1));
        d.push_back(std::conj(h0) * r1 - h1 * std::conj(r0));
    }
    return d;
}

bool mibDecodeFrames(const std::vector<std::array<std::complex<float>, 100>>& fr, int cellId, MibNb& out, int& ports, int& sfn);

bool mibNbRead(const std::vector<cf>& x, int sub5, double fHz, int cellId, MibNb& out, int& ports, int& sfn) {
    constexpr double fsN = 1.92e6;
    static const int st[14] = {0, 138, 275, 412, 549, 686, 823, 960, 1098, 1235, 1372, 1509, 1646, 1783};
    const size_t T = 19200;
    const size_t sub0 = (size_t)((sub5 - 9600 + (int)T) % (int)T);
    // every frame's 100 equalised data symbols
    std::vector<std::array<std::complex<float>, 100>> fr, fr2;   // one antenna port; two (transmit diversity)
    std::vector<std::pair<int, int>> res;
    for (int l = 3; l <= 13; l++) for (int k = 0; k < 12; k++) if (npbchDataRe(l, k, cellId)) res.push_back({l, k});
    Fft fft(128);
    std::vector<cf> sym(128);
    for (size_t s0 = sub0; s0 + 1920 <= x.size(); s0 += T) {
        std::complex<float> g[14][12];
        for (int l = 3; l <= 13; l++) {
            const int cp = l == 7 ? 10 : 9;
            for (int i = 0; i < 128; i++) {
                const size_t at = s0 + (size_t)st[l] + (size_t)cp + (size_t)i;
                sym[(size_t)i] = x[at] * std::polar(1.0f, (float)(-2 * kPi * fHz * (double)at / fsN - 2 * kPi * 7500.0 * i / fsN));
            }
            fft.forward(sym.data());
            for (int k = 0; k < 12; k++) g[l][k] = sym[(size_t)((k - 6 + 128) % 128)];
        }
        std::complex<float> h[2][2];
        chanEst(g, cellId, 0, 1, h);
        std::array<std::complex<float>, 100> d{};
        auto e1 = equalise(g, h, 1, res);
        std::copy(e1.begin(), e1.end(), d.begin());
        fr.push_back(d);
        chanEst(g, cellId, 0, 2, h);
        auto e2 = equalise(g, h, 2, res);
        std::copy(e2.begin(), e2.end(), d.begin());
        fr2.push_back(d);
    }
    if (fr.size() < 8) return false;
    // one port first; with two (the CRC mask says so, or one port fails) the transmit diversity frames
    const bool ok1 = mibDecodeFrames(fr, cellId, out, ports, sfn);
    if (ok1 && ports == 1) return true;
    MibNb o2;
    int p2 = 0, s2 = 0;
    if (mibDecodeFrames(fr2, cellId, o2, p2, s2) && p2 == 2) { out = o2; ports = p2; sfn = s2; return true; }
    return ok1;
}

// the MIB-NB from every frame's 100 equalised NPBCH symbols (frame 0 of the buffer first)
bool mibDecodeFrames(const std::vector<std::array<std::complex<float>, 100>>& fr, int cellId, MibNb& out, int& ports, int& sfn) {
    float scale = 0;
    for (auto& d : fr) for (auto& v : d) scale += std::fabs(v.real()) + std::fabs(v.imag());
    scale = 200.f * (float)fr.size() / std::max(scale, 1e-30f);
    const auto c = gold((uint32_t)cellId, 1600);
    std::array<std::array<std::complex<float>, 100>, 8> th;
    float bestAgree = 0;
    double bestCorr = 0;
    for (int rot = 1; rot >= 0; rot--) {   // the per-frame rotation (Release 14 on), then none (early Release 13 cells)
        for (int f = 0; f < 8; f++) {
            th[(size_t)f] = npbchTheta(cellId, f);
            if (!rot) th[(size_t)f].fill(std::complex<float>(1.f, 0.f));
        }
        for (int h64 = 0; h64 < 64; h64++) {
            const int groups = (int)((h64 + (int)fr.size() - 1) / 64) + 1;
            for (int gi = 0; gi < groups; gi++) {
                std::vector<float> soft(1600, 0.f);
                int used = 0;
                for (size_t f = 0; f < fr.size(); f++) {
                    const int nf = h64 + (int)f;
                    if (nf / 64 != gi) continue;
                    const int j = (nf % 64) / 8;
                    const auto& t = th[(size_t)(nf % 8)];
                    for (int i = 0; i < 100; i++) {
                        const std::complex<float> v = fr[f][(size_t)i] * std::conj(t[(size_t)i]) * scale;
                        const size_t q = (size_t)(200 * j + 2 * i);
                        soft[q] += c[q] ? -v.real() : v.real();
                        soft[q + 1] += c[q + 1] ? -v.imag() : v.imag();
                    }
                    used++;
                }
                if (used < 8) continue;
                std::vector<uint8_t> mib;
                int p = 0;
                float agree = 0;
                if (!npbchDecode(soft, mib, p, agree) || agree <= 0.75f) continue;
                // without the rotation, alignments a few frames off decode too: the one whose soft values best match the re-encoded
                // block (all frames counted) is the right one
                const auto e = npbchEncode(mib, p);
                double corr = 0;
                for (int q = 0; q < 1600; q++) corr += e[(size_t)q] ? -soft[(size_t)q] : soft[(size_t)q];
                if (corr > bestCorr) {
                    bestCorr = corr;
                    bestAgree = agree;
                    out = parseMibNb(mib);
                    ports = p;
                    // the buffer's first frame is frame h64 of a cycle whose high bits are those of group gi
                    sfn = ((out.sfnMsb - gi) & 15) * 64 + h64;
                }
            }
        }
        if (bestAgree > 0) break;
    }
    return bestAgree > 0;
}

// SIB1-NB (36.213 16.4.1.3 - 16.4.1.5.2): with the MIB read (frame number, schedule, deployment, antenna ports), every subframe 4 that
// carries it is taken: 8 parts per repetition (every other frame for 16 frames), each repetition descrambled from its own first frame,
// all summed, then CRC24A and the network fields (BCCH-DL-SCH-Message-NB up to the band). sfn0: the buffer's first frame.
bool sib1NbRead(const std::vector<cf>& x, int sub5, double fHz, int cellId, const MibNb& mib, int ports, int sfn0, Sib1Nb& out) {
    constexpr double fsN = 1.92e6;
    static const int st[14] = {0, 138, 275, 412, 549, 686, 823, 960, 1098, 1235, 1372, 1509, 1646, 1783};
    const int reps = sib1Reps(mib.sib1Sched), tbs = sib1Tbs(mib.sib1Sched);
    if (ports < 1 || ports > 2 || reps == 0 || tbs == 0 || sfn0 < 0) return false;
    const int dataStart = mib.opMode <= 1 ? 3 : 0;
    // in-band: the LTE CRS (same PCI: as many ports as the NRS, shifted by the cell ID; different PCI: one or four ports per the MIB,
    // the shift unknown, all six tried)
    struct Crs { int ports, shift; };
    std::vector<Crs> crsTry;
    if (mib.opMode == 0) crsTry.push_back({ports, cellId % 6});
    else if (mib.opMode == 1) for (int sh = 0; sh < 6; sh++) crsTry.push_back({((mib.opInfo >> 4) & 1) ? 4 : ports, sh});
    else crsTry.push_back({0, 0});
    for (const Crs& crs : crsTry) {
        std::vector<std::pair<int, int>> res;   // in mapping order
        for (int l = 0; l < 14; l++) for (int k = 0; k < 12; k++) if (sib1DataRe(l, k, cellId, ports, dataStart, crs.ports, crs.shift)) res.push_back({l, k});
        const int nRe = (int)res.size();
        const int E = 8 * 2 * nRe;
        const size_t T = 19200;
        const size_t sub0 = (size_t)((sub5 - 9600 + (int)T) % (int)T);
        for (int rel13 = 0; rel13 < 2; rel13++) {
            std::vector<float> soft((size_t)E, 0.f);
            std::map<int, std::vector<uint8_t>> scr;   // a repetition's first frame -> its scrambling bits
            Fft fft(128);
            std::vector<cf> sym(128);
            int parts = 0;
            for (size_t f = 0; sub0 + f * T + 5 * 1920 <= x.size(); f++) {
                const int nf = (int)((sfn0 + (int)f) % 1024);
                int rep = 0, sfi = 0;
                if (!sib1Frame(nf, reps, cellId, rep, sfi)) continue;
                const size_t s4 = sub0 + f * T + 4 * 1920;
                std::complex<float> g[14][12];
                for (int l = 0; l <= 13; l++) {
                    const int cp = (l == 0 || l == 7) ? 10 : 9;
                    for (int i = 0; i < 128; i++) {
                        const size_t at = s4 + (size_t)st[l] + (size_t)cp + (size_t)i;
                        sym[(size_t)i] = x[at] * std::polar(1.0f, (float)(-2 * kPi * fHz * (double)at / fsN - 2 * kPi * 7500.0 * i / fsN));
                    }
                    fft.forward(sym.data());
                    for (int k = 0; k < 12; k++) g[l][k] = sym[(size_t)((k - 6 + 128) % 128)];
                }
                std::complex<float> h[2][2];
                chanEst(g, cellId, 4, ports, h);
                const int first = (nf - 2 * sfi + 1024) % 1024;
                auto it = scr.find(first);
                if (it == scr.end()) it = scr.emplace(first, gold(sib1ScramblingInit(cellId, first, rel13), E)).first;
                const auto& c = it->second;
                int i = 0;
                float mag = 0;
                const std::vector<std::complex<float>> d = equalise(g, h, ports, res);
                for (const auto& v : d) mag += std::abs(v);
                const float sc = (float)d.size() * 1.41f / std::max(mag, 1e-30f);
                for (const auto& v : d) {
                    const size_t q = (size_t)(sfi * 2 * nRe + 2 * i);
                    soft[q] += (c[q] ? -v.real() : v.real()) * sc;
                    soft[q + 1] += (c[q + 1] ? -v.imag() : v.imag()) * sc;
                    i++;
                }
                parts++;
            }
            if (parts < 8) continue;
            std::vector<uint8_t> tb;
            float agree = 0;
            if (npdschDecode(soft, tbs, tb, agree) && parseSib1Nb(tb, out)) return true;
        }
    }
    return false;
}

}  // namespace

CellRead readCell(const std::vector<std::complex<float>>& x) {
    CellRead r;
    const size_t headN = std::min(x.size(), (size_t)(0.2 * 1.92e6));
    const std::vector<cf> head(x.begin(), x.begin() + (long)headN);
    int pos = 0;
    r.npss = npssSearch(head, r.cfoHz, pos);
    if (r.npss < 14.f) return r;
    r.sub5 = ((pos - 412) % 19200 + 19200) % 19200;
    float sc = 0;
    r.pci = nsssCellId(head, r.sub5, r.cfoHz, sc);
    if (r.pci < 0) return r;
    r.mibOk = mibNbRead(x, r.sub5, r.cfoHz, r.pci, r.mib, r.ports, r.sfn);
    if (r.mibOk) r.sib1Ok = sib1NbRead(x, r.sub5, r.cfoHz, r.pci, r.mib, r.ports, r.sfn, r.sib1);
    return r;
}

}  // namespace dect2::nbntn
