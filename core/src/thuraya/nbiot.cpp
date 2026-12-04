#include "dect2/thuraya/nbiot.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace dect2::nbiot {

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

std::complex<float> nrsValue(int l, int k, int cellId) {
    const int ns = l / 7, ls = l % 7, m = k / 6, mp = m + 110 - 1;   // m' = m + N_RB^max,DL - 1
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

uint16_t crc16(const std::vector<uint8_t>& a) {
    uint16_t r = 0;
    for (uint8_t b : a) {
        const bool fb = ((r >> 15) & 1) ^ (b & 1);
        r = (uint16_t)(r << 1);
        if (fb) r ^= 0x1021;
    }
    return r;
}

uint16_t portMask(int ports) { return ports == 2 ? 0xFFFF : ports == 4 ? 0x5555 : 0x0000; }

std::vector<uint8_t> tbcc(const std::vector<uint8_t>& c) {   // 3 x K coded bits, stream-major (d0 then d1 then d2)
    std::vector<uint8_t> d(3 * (size_t)kK);
    for (int k = 0; k < kK; k++) {
        uint32_t r = 0;
        for (int i = 0; i <= 6; i++) r |= (uint32_t)c[(size_t)((k - i + kK) % kK)] << (6 - i);
        for (int s = 0; s < 3; s++) d[(size_t)(s * kK + k)] = (uint8_t)(__builtin_popcount(r & kG[s]) & 1);
    }
    return d;
}

// e index (0 .. 1599) -> coded bit index (stream * K + k), from the sub-block interleaver and the circular buffer
const std::vector<int>& rateMap() {
    static const std::vector<int> map = [] {
        const int C = 32, R = (kK + C - 1) / C, ND = R * C - kK;
        std::vector<int> v;   // the circular buffer, -1 = dummy
        for (int s = 0; s < 3; s++)
            for (int j = 0; j < C; j++)
                for (int r = 0; r < R; r++) {
                    const int y = r * C + kPerm[j];
                    v.push_back(y < ND ? -1 : s * kK + (y - ND));
                }
        std::vector<int> e;
        for (size_t j = 0; (int)e.size() < kE; j++)
            if (v[j % v.size()] >= 0) e.push_back(v[j % v.size()]);
        return e;
    }();
    return map;
}
}  // namespace

std::vector<uint8_t> npbchEncode(const std::vector<uint8_t>& mib34, int ports) {
    std::vector<uint8_t> c(mib34.begin(), mib34.begin() + kA);
    const uint16_t p = (uint16_t)(crc16(c) ^ portMask(ports));
    for (int i = 15; i >= 0; i--) c.push_back((uint8_t)((p >> i) & 1));
    const auto d = tbcc(c);
    const auto& m = rateMap();
    std::vector<uint8_t> e(kE);
    for (int i = 0; i < kE; i++) e[(size_t)i] = d[(size_t)m[(size_t)i]];
    return e;
}

bool npbchDecode(const std::vector<float>& soft, std::vector<uint8_t>& mib34, int& ports, float& agree) {
    agree = 0;
    if (soft.size() < (size_t)kE) return false;
    const auto& m = rateMap();
    std::vector<float> L(3 * (size_t)kK, 0.f);
    for (int i = 0; i < kE; i++) L[(size_t)m[(size_t)i]] += soft[(size_t)i];
    // wrap-around Viterbi: three passes over the block, the middle one kept; state = the last six inputs (newest in bit 5)
    constexpr int NS = 64, steps = 3 * kK;
    std::vector<float> pm(NS, 0.f), nm(NS);
    std::vector<uint8_t> from((size_t)steps * NS);
    for (int t = 0; t < steps; t++) {
        const int k = t % kK;
        for (int ns = 0; ns < NS; ns++) {
            const int b = ns >> 5;
            float best = -1e30f;
            int bs = 0;
            for (int x = 0; x < 2; x++) {
                const int s = ((ns & 0x1F) << 1) | x;
                const uint32_t r = ((uint32_t)b << 6) | (uint32_t)s;
                float mtr = pm[(size_t)s];
                for (int q = 0; q < 3; q++) {
                    const float l = L[(size_t)(q * kK + k)];
                    mtr += (__builtin_popcount(r & kG[q]) & 1) ? -l : l;
                }
                if (mtr > best) { best = mtr; bs = s; }
            }
            nm[(size_t)ns] = best;
            from[(size_t)t * NS + (size_t)ns] = (uint8_t)bs;
        }
        const float mx = *std::max_element(nm.begin(), nm.end());
        for (int s = 0; s < NS; s++) pm[(size_t)s] = nm[(size_t)s] - mx;
    }
    int st = (int)(std::max_element(pm.begin(), pm.end()) - pm.begin());
    std::vector<uint8_t> bits(steps);
    for (int t = steps - 1; t >= 0; t--) {
        bits[(size_t)t] = (uint8_t)(st >> 5);
        st = from[(size_t)t * NS + (size_t)st];
    }
    std::vector<uint8_t> c(bits.begin() + kK, bits.begin() + 2 * kK);
    std::vector<uint8_t> a(c.begin(), c.begin() + kA);
    uint16_t rx = 0;
    for (int i = 0; i < 16; i++) rx = (uint16_t)((rx << 1) | c[(size_t)(kA + i)]);
    const uint16_t mask = (uint16_t)(rx ^ crc16(a));
    if (mask == 0x0000) ports = 1;
    else if (mask == 0xFFFF) ports = 2;
    else return false;
    const auto e = npbchEncode(a, ports);
    int n = 0, ok = 0;
    for (int i = 0; i < kE; i++) {
        if (soft[(size_t)i] == 0.f) continue;
        n++;
        if ((soft[(size_t)i] > 0) == (e[(size_t)i] == 0)) ok++;
    }
    agree = n ? (float)ok / (float)n : 0.f;
    mib34 = a;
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

}  // namespace dect2::nbiot
