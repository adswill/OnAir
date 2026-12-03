// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// DARC (Data Radio Channel, ETSI EN 300 751): the block code of the 16 kbit/s data on the 76 kHz subcarrier of FM broadcast.
// A block is a 16-bit block identification code (BIC) and 272 scrambled bits. An information block (BIC1 - BIC3) carries 176 information bits, a 14-bit CRC
// (x^14 + x^11 + x^2 + 1) and 82 parity bits; a BIC4 block is 272 vertical parity bits. Header-only, shared by the receiver and its test generator.
#pragma once
#include <cstdint>
#include <map>
#include <utility>

namespace dect2::darc {

constexpr uint16_t kBic[4] = {0x135E, 0x74A6, 0xA791, 0xC875};
constexpr int kBicBits = 16, kBodyBits = 272, kBlockBits = 288, kInfoBits = 176, kCrcBits = 14, kParityBits = 82;

struct R82 { uint64_t lo = 0, hi = 0; bool operator<(const R82& o) const { return hi != o.hi ? hi < o.hi : lo < o.lo; } bool zero() const { return !lo && !hi; } };

// bits (one per byte, MSB first) times x^shift modulo the parity polynomial g = x^82+x^77+x^76+x^71+x^67+x^66+x^56+x^52+x^48+x^40+x^36+x^34+x^24+x^22+x^18+x^10+x^4+1
inline R82 mod82(const uint8_t* bits, int n, int shift) {
    constexpr uint64_t kLo = (1ull << 56) | (1ull << 52) | (1ull << 48) | (1ull << 40) | (1ull << 36) | (1ull << 34) | (1ull << 24) | (1ull << 22) | (1ull << 18) | (1ull << 10) | (1ull << 4) | 1ull;
    constexpr uint64_t kHi = (1ull << 13) | (1ull << 12) | (1ull << 7) | (1ull << 3) | (1ull << 2);   // x^77, x^76, x^71, x^67, x^66
    R82 r;
    for (int i = 0; i < n + shift; i++) {
        const uint64_t top = (r.hi >> 17) & 1;
        r.hi = ((r.hi << 1) | (r.lo >> 63)) & 0x3FFFF;
        r.lo = (r.lo << 1) | (i < n ? (uint64_t)(bits[i] & 1) : 0ull);
        if (top) { r.lo ^= kLo; r.hi ^= kHi; }
    }
    return r;
}
inline int bit82(const R82& r, int deg) { return (int)(deg < 64 ? (r.lo >> deg) & 1 : (r.hi >> (deg - 64)) & 1); }

// bits times x^14 modulo x^14 + x^11 + x^2 + 1: the 14 CRC bits (MSB first they follow the 176 information bits)
inline uint16_t crc14(const uint8_t* bits, int n) {
    uint16_t r = 0;
    for (int i = 0; i < n + 14; i++) {
        const uint16_t top = (r >> 13) & 1;
        r = (uint16_t)(((r << 1) | (i < n ? (bits[i] & 1) : 0)) & 0x3FFF);
        if (top) r ^= 0x805;
    }
    return r;
}

// 176 information bits (MSB first, one per byte) -> the 272 bits of an information block, before scrambling: information, CRC, parity
inline void encodeInfo(const uint8_t* info176, uint8_t* body272) {
    for (int i = 0; i < kInfoBits; i++) body272[i] = info176[i] & 1;
    const uint16_t c = crc14(body272, kInfoBits);
    for (int i = 0; i < kCrcBits; i++) body272[kInfoBits + i] = (c >> (13 - i)) & 1;
    const R82 p = mod82(body272, kInfoBits + kCrcBits, kParityBits);
    for (int i = 0; i < kParityBits; i++) body272[kInfoBits + kCrcBits + i] = (uint8_t)bit82(p, 81 - i);
}

// The scrambler x^9 + x^4 + 1 (shift register 101010101, restarted at the first bit after each BIC); the 272 bits it XORs onto a block body.
// variant 0 takes the feedback from stages 4 and 9, variant 1 from stages 5 and 9 (the mirror image): the receiver tries both and keeps the one that passes the CRC.
inline void scrambleSeq(int variant, uint8_t* out272) {
    int r[10] = {0, 1, 0, 1, 0, 1, 0, 1, 0, 1};
    const int t = variant ? 5 : 4;
    for (int i = 0; i < kBodyBits; i++) {
        const int o = r[t] ^ r[9];
        out272[i] = (uint8_t)o;
        for (int k = 9; k >= 2; k--) r[k] = r[k - 1];
        r[1] = o;
    }
}

// The syndromes of all single and double bit errors of a 272-bit word, to the position pair (second = 0xFFFF for a single error). Built once.
inline const std::map<R82, std::pair<uint16_t, uint16_t>>& errorTable() {
    static const std::map<R82, std::pair<uint16_t, uint16_t>> t = [] {
        std::map<R82, std::pair<uint16_t, uint16_t>> m;
        static R82 s[kBodyBits];
        uint8_t w[kBodyBits] = {0};
        for (int i = 0; i < kBodyBits; i++) { w[i] = 1; s[i] = mod82(w, kBodyBits, 0); w[i] = 0; m.emplace(s[i], std::make_pair((uint16_t)i, (uint16_t)0xFFFF)); }
        for (int i = 0; i < kBodyBits; i++) for (int j = i + 1; j < kBodyBits; j++) { R82 x; x.lo = s[i].lo ^ s[j].lo; x.hi = s[i].hi ^ s[j].hi; m.emplace(x, std::make_pair((uint16_t)i, (uint16_t)j)); }
        return m;
    }();
    return t;
}

} // namespace dect2::darc
