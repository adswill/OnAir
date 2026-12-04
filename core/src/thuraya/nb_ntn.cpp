// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/thuraya/nb_ntn.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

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

// port 2000: l' = N - 2 (5) with v = 0, l' = N - 1 (6) with v = 3, in both slots; k = 6m + (v + v_shift) mod 6, m = 0, 1
bool nrsRe(int l, int k, int cellId) {
    const int ls = l % 7;
    if (ls != 5 && ls != 6) return false;
    const int v = ls == 5 ? 0 : 3, off = (v + cellId % 6) % 6;
    return k % 6 == off;
}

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

bool sib1DataRe(int l, int k, int cellId, int ports, int dataStart) {
    if (l < dataStart || l > 13 || k < 0 || k > 11) return false;
    if (dataStart > 0 && (l == 4 || l == 7 || l == 11) && k % 3 == cellId % 3) return false;   // in-band: LTE CRS (2 ports, same PCI)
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

}  // namespace dect2::nbntn
