// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/auracast/auracast_big.h"
#include <algorithm>

namespace dect2 {
namespace auracast {

uint32_t bisAccessAddress(uint32_t seedAa, int n) {
    const uint32_t d = (uint32_t)((35 * n + 42) % 128);
    auto b = [&](int i) { return (d >> i) & 1u; };
    // DW = D0 D0 D0 D0 D0 D0 D1 D6 | D1 0 D5 D4 0 D3 D2 0 | 0x0000 (most significant bit first)
    const uint32_t hi = b(0) * 0xFCu | b(1) << 1 | b(6);
    const uint32_t lo = b(1) << 7 | b(5) << 5 | b(4) << 4 | b(3) << 2 | b(2) << 1;
    return seedAa ^ (hi << 24 | lo << 16);
}

namespace {
uint16_t perm(uint16_t x) {
    auto rev8 = [](uint32_t v) { uint32_t r = 0; for (int i = 0; i < 8; i++) r |= ((v >> i) & 1u) << (7 - i); return r; };
    return (uint16_t)(rev8(x & 0xFF) | rev8(x >> 8) << 8);
}
uint16_t mam(uint16_t a, uint16_t b) { return (uint16_t)(17u * a + b); }
uint16_t prnS(uint16_t chanId, uint16_t counter) {
    uint16_t p = counter ^ chanId;
    for (int i = 0; i < 3; i++) p = mam(perm(p), chanId);
    return p;
}
}

uint16_t csa2PrnE(uint16_t chanId, uint16_t counter) { return prnS(chanId, counter) ^ chanId; }

bool csa2Subevents(uint16_t chanId, uint64_t chMap, uint16_t counter, int nse, std::vector<int>& out) {
    out.clear();
    std::vector<int> used;
    for (int i = 0; i < 37; i++) if (chMap >> i & 1) used.push_back(i);
    const int N = (int)used.size();
    if (N == 0 || nse < 1) return false;
    const uint16_t ps = prnS(chanId, counter), pe = ps ^ chanId;
    const int um = pe % 37;
    int idx = (chMap >> um & 1) ? (int)(std::find(used.begin(), used.end(), um) - used.begin()) : (int)(((uint32_t)N * pe) >> 16);
    out.push_back(used[(size_t)idx]);
    const int d = std::max(1, std::max(std::min(3, N - 5), std::min(11, N - 10)));
    uint16_t last = ps;
    for (int se = 2; se <= nse; se++) {
        const uint16_t lu = mam(perm(last), chanId);
        const uint16_t pse = lu ^ chanId;
        last = lu;
        idx = (int)(((uint32_t)idx + (uint32_t)d + (((uint32_t)pse * (uint32_t)std::max(1, N - 2 * d + 1)) >> 16)) % (uint32_t)N);
        out.push_back(used[(size_t)idx]);
    }
    return true;
}

} // namespace auracast
} // namespace dect2
