// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// GMR-1 channel coding from ETSI TS 101 376-5-3 V1.2.1 (GMR-1 05.003). See gmr1_l1.h.
#include "dect2/thuraya/gmr1_l1.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace dect2::gmr1 {

// ---- CRC (4.3) ----
static uint32_t crcPoly(int n) {
    // g8 = D8+D7+D4+D3+D+1, g12 = D12+D11+D3+D2+D+1, g16 = D16+D12+D5+1 (without the top term)
    return n == 8 ? 0x9Bu : n == 12 ? 0x80Fu : 0x1021u;
}

static uint32_t crcReg(const uint8_t* bits, size_t k, int n) {
    const uint32_t poly = crcPoly(n), top = 1u << (n - 1), mask = (1u << n) - 1;
    uint32_t r = 0;
    for (size_t i = 0; i < k; i++) {
        const uint32_t fb = ((r & top) ? 1u : 0u) ^ (bits[i] & 1u);
        r = (r << 1) & mask;
        if (fb) r ^= poly;
    }
    return r;
}

Bits crc(const uint8_t* bits, size_t k, int n) {
    const uint32_t r = crcReg(bits, k, n);
    Bits p((size_t)n);
    for (int i = 0; i < n; i++) p[(size_t)i] = (uint8_t)((r >> (n - 1 - i)) & 1u);
    return p;
}

bool crcOk(const uint8_t* bits, size_t k, int n) {
    const Bits p = crc(bits, k, n);
    for (int i = 0; i < n; i++) if (p[(size_t)i] != (bits[k + (size_t)i] & 1)) return false;
    return true;
}

// ---- convolutional codes (4.4.1): polynomials as delay masks, bit d = coefficient of D^d ----
static const std::vector<uint8_t>& polys(Code c) {
    static const std::vector<uint8_t> r12 = {0x19, 0x17};                    // 1+D3+D4, 1+D+D2+D4
    static const std::vector<uint8_t> r13 = {0x15, 0x1B, 0x1F};              // 1+D2+D4, 1+D+D3+D4, 1+D+D2+D3+D4
    static const std::vector<uint8_t> r14 = {0x19, 0x17, 0x15, 0x1F};        // 1+D3+D4, 1+D+D2+D4, 1+D2+D4, 1+D+D2+D3+D4
    static const std::vector<uint8_t> r15 = {0x15, 0x1B, 0x1F, 0x1D, 0x17};  // 1+D2+D4, 1+D+D3+D4, 1+D+D2+D3+D4, 1+D2+D3+D4, 1+D+D2+D4
    switch (c) {
    case Code::R12: return r12;
    case Code::R13: return r13;
    case Code::R14: return r14;
    default: return r15;
    }
}

static inline int parity(unsigned v) { return __builtin_popcount(v) & 1; }

Bits convEncode(const Bits& u, Code c) {
    const auto& g = polys(c);
    Bits out;
    out.reserve((u.size() + 4) * g.size());
    unsigned reg = 0;   // bit d = u(k - d)
    for (size_t k = 0; k < u.size() + 4; k++) {
        const unsigned in = k < u.size() ? (u[k] & 1u) : 0u;
        reg = ((reg << 1) | in) & 0x1F;
        for (uint8_t p : g) out.push_back((uint8_t)parity(reg & p));
    }
    return out;
}

Bits convDecode(const Soft& cs, size_t k, Code c, float* metric) {
    const auto& g = polys(c);
    const size_t n = g.size(), steps = k + 4;
    constexpr int S = 16;   // state = the last 4 inputs, bit 0 newest
    constexpr float NEG = -1e30f;
    std::vector<float> pm(S, NEG), nm(S);
    pm[0] = 0;
    std::vector<uint8_t> dec(steps * S);   // the previous state's oldest bit
    // branch outputs for (state, input)
    uint8_t outs[S][2][5];
    for (int s = 0; s < S; s++)
        for (int b = 0; b < 2; b++) {
            const unsigned reg = ((unsigned)s << 1 | (unsigned)b) & 0x1F;
            for (size_t i = 0; i < n; i++) outs[s][b][i] = (uint8_t)parity(reg & g[i]);
        }
    for (size_t t = 0; t < steps; t++) {
        std::fill(nm.begin(), nm.end(), NEG);
        const float* x = cs.data() + t * n;
        const bool tail = t >= k;
        for (int s = 0; s < S; s++) {
            if (pm[(size_t)s] <= NEG / 2) continue;
            for (int b = 0; b < (tail ? 1 : 2); b++) {
                float bm = 0;
                for (size_t i = 0; i < n; i++) {
                    const float v = (t * n + i) < cs.size() ? x[i] : 0.f;
                    bm += outs[s][b][i] ? -v : v;
                }
                const int ns = ((s << 1) | b) & 0xF;
                const float m = pm[(size_t)s] + bm;
                if (m > nm[(size_t)ns]) { nm[(size_t)ns] = m; dec[t * S + (size_t)ns] = (uint8_t)((s >> 3) & 1); }
            }
        }
        pm.swap(nm);
    }
    if (metric) *metric = pm[0];
    Bits u(steps);
    int s = 0;
    for (size_t t = steps; t-- > 0;) {
        u[t] = (uint8_t)(s & 1);
        s = (s >> 1) | (dec[t * S + (size_t)s] << 3);
    }
    u.resize(k);
    return u;
}

// List Viterbi (parallel: the L best paths into every state), terminated in state 0. The paths come out best first.
std::vector<Bits> convDecodeList(const Soft& cs, size_t k, Code c, int L) {
    const auto& g = polys(c);
    const size_t n = g.size(), steps = k + 4;
    constexpr int S = 16;
    constexpr float NEG = -1e30f;
    L = std::clamp(L, 1, 32);
    std::vector<float> pm((size_t)S * L, NEG), nm((size_t)S * L);
    pm[0] = 0;
    std::vector<uint8_t> bp(steps * S * (size_t)L);   // (the previous state's oldest bit << 5) | the previous rank
    uint8_t outs[S][2][5];
    for (int s = 0; s < S; s++)
        for (int b = 0; b < 2; b++) {
            const unsigned reg = ((unsigned)s << 1 | (unsigned)b) & 0x1F;
            for (size_t i = 0; i < n; i++) outs[s][b][i] = (uint8_t)parity(reg & g[i]);
        }
    std::vector<std::pair<float, uint8_t>> cand((size_t)2 * L);
    for (size_t t = 0; t < steps; t++) {
        const float* x = cs.data() + t * n;
        const bool tail = t >= k;
        std::fill(nm.begin(), nm.end(), NEG);
        for (int ns = 0; ns < S; ns++) {
            const int b = ns & 1;
            if (tail && b) continue;
            int nc = 0;
            for (int old = 0; old < 2; old++) {
                const int ps = (ns >> 1) | (old << 3);
                float bm = 0;
                for (size_t i = 0; i < n; i++) {
                    const float v = (t * n + i) < cs.size() ? x[i] : 0.f;
                    bm += outs[ps][b][i] ? -v : v;
                }
                for (int l = 0; l < L; l++) {
                    const float m = pm[(size_t)ps * L + l];
                    if (m <= NEG / 2) break;
                    cand[(size_t)nc++] = {m + bm, (uint8_t)(old << 5 | l)};
                }
            }
            const int keep = std::min(nc, L);
            std::partial_sort(cand.begin(), cand.begin() + keep, cand.begin() + nc, [](const auto& a, const auto& b2) { return a.first > b2.first; });
            for (int l = 0; l < keep; l++) { nm[(size_t)ns * L + l] = cand[(size_t)l].first; bp[(t * S + (size_t)ns) * L + l] = cand[(size_t)l].second; }
        }
        pm.swap(nm);
    }
    std::vector<Bits> out;
    for (int r0 = 0; r0 < L; r0++) {
        if (pm[(size_t)r0] <= NEG / 2) break;
        Bits u(steps);
        int s = 0, r = r0;
        for (size_t t = steps; t-- > 0;) {
            u[t] = (uint8_t)(s & 1);
            const uint8_t e = bp[(t * S + (size_t)s) * L + r];
            r = e & 31;
            s = (s >> 1) | ((e >> 5) << 3);
        }
        u.resize(k);
        out.push_back(std::move(u));
    }
    return out;
}

namespace { thread_local int tListSize = 1; }
ListDecoding::ListDecoding(int L) : prev_(tListSize) { tListSize = L; }
ListDecoding::~ListDecoding() { tListSize = prev_; }

// ---- interleaver (4.8.1) ----
template <class T> std::vector<T> interleave(const std::vector<T>& c, int N) {
    std::vector<T> e(c.size());
    const size_t len = (size_t)N * 8;
    for (size_t k = 0; k < len && k < c.size(); k++) {
        const size_t i = k >> 3, j = (5 * k) & 7;
        e[i + (size_t)N * j] = c[k];
    }
    return e;
}

template <class T> std::vector<T> deinterleave(const std::vector<T>& e, int N) {
    std::vector<T> c(e.size());
    const size_t len = (size_t)N * 8;
    for (size_t k = 0; k < len && k < e.size(); k++) {
        const size_t i = k >> 3, j = (5 * k) & 7;
        c[k] = e[i + (size_t)N * j];
    }
    return c;
}

template std::vector<uint8_t> interleave(const std::vector<uint8_t>&, int);
template std::vector<float> interleave(const std::vector<float>&, int);
template std::vector<uint8_t> deinterleave(const std::vector<uint8_t>&, int);
template std::vector<float> deinterleave(const std::vector<float>&, int);

// ---- scrambler (4.9): register D1..D15 loaded with i(D) = 1 + D + D3 + D6 + D8 + D10 + D11 + D14, mask = first ^ last element ----
Bits scramblerMask(size_t n) {
    uint16_t r = 0x4D4B;
    Bits m(n);
    for (size_t i = 0; i < n; i++) {
        const int b = ((r >> 14) ^ r) & 1;
        r = (uint16_t)((r << 1) | b);
        m[i] = (uint8_t)b;
    }
    return m;
}

void scramble(Bits& b) {
    const Bits m = scramblerMask(b.size());
    for (size_t i = 0; i < b.size(); i++) b[i] ^= m[i];
}

void descramble(Soft& s) {
    const Bits m = scramblerMask(s.size());
    for (size_t i = 0; i < s.size(); i++) if (m[i]) s[i] = -s[i];
}

Bits octetsToBits(const uint8_t* o, size_t nOctets) {
    Bits b(nOctets * 8);
    for (size_t i = 0; i < nOctets; i++)
        for (int j = 0; j < 8; j++) b[i * 8 + (size_t)j] = (uint8_t)((o[i] >> j) & 1);
    return b;
}

std::vector<uint8_t> bitsToOctets(const uint8_t* b, size_t nBits) {
    std::vector<uint8_t> o((nBits + 7) / 8, 0);
    for (size_t i = 0; i < nBits; i++) if (b[i] & 1) o[i / 8] |= (uint8_t)(1u << (i % 8));
    return o;
}

// ---- generic block: data -> CRC16 -> conv ----
static Bits protect(const uint8_t* msg, size_t nBits, Code c) {
    const size_t nOct = (nBits + 7) / 8;
    Bits u = octetsToBits(msg, nOct);
    u.resize(nBits);
    const Bits p = crc(u.data(), nBits, 16);
    u.insert(u.end(), p.begin(), p.end());
    return convEncode(u, c);
}

static Decoded unprotect(const Soft& c, size_t nBits, Code code) {
    Decoded d;
    float m = 0;
    Bits u = convDecode(c, nBits + 16, code, &m);
    d.ok = crcOk(u.data(), nBits, 16);
    if (!d.ok && tListSize > 1) {
        // CRC-aided list decoding: the next best paths, the first with a good CRC (about half a dB; L more chances for a false pass)
        const auto list = convDecodeList(c, nBits + 16, code, tListSize);
        for (size_t i = 1; i < list.size(); i++)
            if (crcOk(list[i].data(), nBits, 16)) { u = list[i]; d.ok = true; d.listRank = (int)i; break; }
    }
    d.octets = bitsToOctets(u.data(), nBits);
    float norm = 0;
    for (float v : c) norm += std::fabs(v);
    d.metric = norm > 0 ? m / norm : 0;
    return d;
}

// BCCH (6.1)
Bits encodeBcch(const uint8_t msg[24]) {
    Bits e = interleave(protect(msg, 192, Code::R12), 53);
    scramble(e);
    return e;
}

Decoded decodeBcch(const Soft& e) {
    Soft s = e;
    s.resize(424);
    descramble(s);
    return unprotect(deinterleave(s, 53), 192, Code::R12);
}

// PCH / AGCH / CBCH (6.2, 6.3, 6.6): 4 pad bits on each side, then scrambled over 432
Bits encodeDc6(const uint8_t msg[24]) {
    const Bits il = interleave(protect(msg, 192, Code::R12), 53);
    Bits e(432, 0);
    std::copy(il.begin(), il.end(), e.begin() + 4);
    scramble(e);
    return e;
}

Decoded decodeDc6(const Soft& e) {
    Soft s = e;
    s.resize(432);
    descramble(s);
    const Soft il(s.begin() + 4, s.begin() + 428);
    return unprotect(deinterleave(il, 53), 192, Code::R12);
}

// SDCCH (6.7): 84 bits, rate 1/4, 52 x 8 interleaver read into two blocks of 208
std::vector<Bits> encodeSdcch(const uint8_t* msg11) {
    const Bits il = interleave(protect(msg11, 84, Code::R14), 52);
    std::vector<Bits> b(2);
    b[0].assign(il.begin(), il.begin() + 208);
    b[1].assign(il.begin() + 208, il.end());
    scramble(b[0]);
    scramble(b[1]);
    return b;
}

Decoded decodeSdcch(const Soft& b0, const Soft& b1) {
    Soft s0 = b0, s1 = b1;
    s0.resize(208); s1.resize(208);
    descramble(s0); descramble(s1);
    Soft il(s0);
    il.insert(il.end(), s1.begin(), s1.end());
    return unprotect(deinterleave(il, 52), 84, Code::R14);
}

// FACCH3 (6.9): rate 1/4 -> 384, split by generator into four 96-bit blocks, each 12 x 8 interleaved and scrambled
std::vector<Bits> encodeFacch3(const uint8_t* msg10) {
    const Bits c = protect(msg10, 76, Code::R14);
    std::vector<Bits> out(4);
    for (int B = 0; B < 4; B++) {
        Bits blk(96);
        for (size_t j = 0; j < 96; j++) blk[j] = c[j * 4 + (size_t)B];
        out[(size_t)B] = interleave(blk, 12);
        scramble(out[(size_t)B]);
    }
    return out;
}

Decoded decodeFacch3(const Soft* blocks96[4]) {
    Soft c(384, 0.f);
    for (int B = 0; B < 4; B++) {
        if (!blocks96[B]) continue;
        Soft s = *blocks96[B];
        s.resize(96);
        descramble(s);
        const Soft d = deinterleave(s, 12);
        for (size_t j = 0; j < 96; j++) c[j * 4 + (size_t)B] = d[j];
    }
    return unprotect(c, 76, Code::R14);
}

// FACCH9 (6.11): rate 1/2 -> 640, 80 x 8, 4 pad bits each side, scrambled over 648
Bits encodeFacch9(const uint8_t* msg38) {
    const Bits il = interleave(protect(msg38, 300, Code::R12), 80);
    Bits e(648, 0);
    std::copy(il.begin(), il.end(), e.begin() + 4);
    scramble(e);
    return e;
}

Decoded decodeFacch9(const Soft& x648) {
    Soft s = x648;
    s.resize(648);
    descramble(s);
    return unprotect(deinterleave(Soft(s.begin() + 4, s.begin() + 644), 80), 300, Code::R12);
}

// FACCH6 (6.10): rate 1/2 -> 416, 52 x 8, 2 pad bits each side, scrambled over 420
Bits encodeFacch6(const uint8_t* msg24) {
    const Bits il = interleave(protect(msg24, 188, Code::R12), 52);
    Bits e(420, 0);
    std::copy(il.begin(), il.end(), e.begin() + 2);
    scramble(e);
    return e;
}

Decoded decodeFacch6(const Soft& x420) {
    Soft s = x420;
    s.resize(420);
    descramble(s);
    return unprotect(deinterleave(Soft(s.begin() + 2, s.begin() + 418), 52), 188, Code::R12);
}

// TACCH / GBCH (6.12, 6.13): rate 1/2 -> 256, 32 x 8 read into two blocks of 128 with 2 zero bits on each side
std::vector<Bits> encodeDc2(const uint8_t* msg14) {
    const Bits il = interleave(protect(msg14, 108, Code::R12), 32);
    std::vector<Bits> b(2, Bits(132, 0));
    for (int B = 0; B < 2; B++) {
        std::copy(il.begin() + B * 128, il.begin() + (B + 1) * 128, b[(size_t)B].begin() + 2);
        scramble(b[(size_t)B]);
    }
    return b;
}

Decoded decodeDc2(const Soft& b0, const Soft& b1) {
    Soft il;
    for (const Soft* b : {&b0, &b1}) {
        Soft s = *b;
        s.resize(132);
        descramble(s);
        il.insert(il.end(), s.begin() + 2, s.begin() + 130);
    }
    return unprotect(deinterleave(il, 32), 108, Code::R12);
}

Soft nt3FacchStrip(const Soft& e) {
    Soft y;
    y.reserve(96);
    for (size_t j = 0; j < e.size() && j < 104; j++) if (j < 22 || j >= 30) y.push_back(e[j]);
    return y;
}

Soft ntnStrip(const Soft& e, int N) {
    // e = y(0..51), status 4, y(52..n); y = m encrypted; m = x(0..51), SACCH 10, x(52..)
    Soft y;
    for (size_t j = 0; j < e.size(); j++) if (j < 52 || j >= 56) y.push_back(e[j]);
    Soft x;
    for (size_t j = 0; j < y.size(); j++) if (j < 52 || j >= 62) x.push_back(y[j]);
    x.resize(N == 6 ? 420 : 648);
    return x;
}

} // namespace dect2::gmr1
