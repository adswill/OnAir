// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// ISM remotes, the 4.9 addition: Security+ 2.0 garage door remotes (Chamberlain, LiftMaster, Craftsman and others), 310, 315 and 390 MHz, OOK.
//
// Layout facts, read from two open-source references (facts only, the code is our own):
//   * rtl_433 src/devices/secplus_v2.c, GPL-2.0-or-later, Copyright (C) 2020 Peter Shipley, based on Clayton Smith's work
//     (https://github.com/merbanan/rtl_433/blob/master/src/devices/secplus_v2.c)
//   * argilo/secplus, secplus.py, GPL-3.0, Copyright 2016, 2020-2024 Clayton Smith (https://github.com/argilo/secplus)
// The public description of the scheme is US patent application US20110317835A1.
//
// On air: chips of 230 us (OOK, pulse code), each data bit Manchester coded (0 = chips 10, 1 = chips 01). Two packets, about 10 ms apart,
// each one: a preamble of 16 zero bits and 4 one bits, 2 header bits [0, half], then 40 bits of one half:
//   2 bits   packet type, 00 = 30 payload bits (the only type decoded here)
//   8 bits   indicator: 4 bits order, 4 bits invert
//   30 bits  payload, three interleaved 10 bit parts (payload[3j + k] = part k, bit j)
// The order and invert indicators permute and invert the parts. Part 0 and part 1 of both halves give the 40 bit fixed code: 20 bits from half 0
// (high) and 20 bits from half 1 (low). The rolling code is 18 ternary digits (9 per half) read from the indicator pairs and part 2, then
// assembled into a 28 bit value and bit-reversed. The rolling code is shown as received; it is never decoded further.
//
// Fixed fields shown: button = bits 32 .. 39 of the fixed code, remote id = bits 0 .. 31.
#include "ism_internal.h"
#include <cstdio>

namespace dect2 {
namespace ism_detail {

namespace {

std::string hexs(const char* fmt, unsigned long long v) { char b[32]; snprintf(b, sizeof b, fmt, v); return b; }

// the order and invert tables of the indicator (index = the 4 bit indicator value); -1 marks an illegal value
bool secplusTables(unsigned oi, unsigned ii, int ord[3], int inv[3]) {
    static const int O[16][3] = {{0, 2, 1}, {2, 0, 1}, {0, 1, 2}, {-1, -1, -1}, {1, 2, 0}, {1, 0, 2}, {2, 1, 0}, {-1, -1, -1},
                                 {1, 2, 0}, {2, 1, 0}, {0, 1, 2}, {-1, -1, -1}, {-1, -1, -1}, {-1, -1, -1}, {-1, -1, -1}, {-1, -1, -1}};
    static const int I[16][3] = {{1, 1, 0}, {0, 1, 0}, {0, 0, 1}, {-1, -1, -1}, {1, 1, 1}, {1, 0, 1}, {0, 1, 1}, {-1, -1, -1},
                                 {1, 0, 0}, {0, 0, 0}, {1, 0, 1}, {-1, -1, -1}, {-1, -1, -1}, {-1, -1, -1}, {-1, -1, -1}, {-1, -1, -1}};
    if (O[oi][0] < 0 || I[ii][0] < 0) return false;
    for (int k = 0; k < 3; k++) { ord[k] = O[oi][k]; inv[k] = I[ii][k]; }
    return true;
}

// one half (40 data bits, c[0 .. 39]) -> the 20 fixed bits and the 9 rolling digits; false when it is not a standard half
bool secplusHalf(const uint8_t* c, uint32_t& fixed20, uint8_t digits[9]) {
    if (c[0] || c[1]) return false;                                  // only packet type 00 (30 payload bits)
    int ord[3], inv[3];
    if (!secplusTables((unsigned)(c[2] << 3 | c[3] << 2 | c[4] << 1 | c[5]), (unsigned)(c[6] << 3 | c[7] << 2 | c[8] << 1 | c[9]), ord, inv)) return false;
    const uint8_t* p = c + 10;                                       // 30 payload bits
    uint8_t parts[3][10], perm[3][10];
    for (int k = 0; k < 3; k++) for (int j = 0; j < 10; j++) perm[k][j] = p[3 * j + k];
    for (int k = 0; k < 3; k++) for (int j = 0; j < 10; j++) parts[ord[k]][j] = inv[k] ? (uint8_t)(perm[k][j] ^ 1) : perm[k][j];
    for (int i = 0; i < 4; i++) digits[i] = (uint8_t)(c[2 + 2 * i] << 1 | c[3 + 2 * i]);        // the indicator pairs
    for (int j = 0; j < 5; j++) {                                                               // part 2 pairs
        digits[4 + j] = (uint8_t)(parts[2][2 * j] << 1 | parts[2][2 * j + 1]);
        if (digits[4 + j] == 3) return false;                                                    // 3 is not a ternary digit
    }
    for (int i = 0; i < 4; i++) if (digits[i] == 3) return false;
    fixed20 = 0;
    for (int j = 0; j < 10; j++) fixed20 = fixed20 << 1 | parts[0][j];
    for (int j = 0; j < 10; j++) fixed20 = fixed20 << 1 | parts[1][j];
    return true;
}

uint32_t reverse28(uint32_t n) {
    uint32_t r = 0;
    for (int i = 0; i < 28; i++) { r = r << 1 | (n & 1); n >>= 1; }
    return r;
}

} // namespace

void decSecplusV2(Bits& B, Out& out) {
    // the preamble as chips: 16 zero bits and 4 one bits, Manchester coded
    uint8_t pat[5] = {0};
    int k = 0;
    auto chip = [&](int c) { if (c) pat[k >> 3] |= (uint8_t)(0x80 >> (k & 7)); k++; };
    for (int i = 0; i < 20; i++) { const int one = i >= 16; chip(one ? 0 : 1); chip(one ? 1 : 0); }
    // the two packets of a burst are often in different rows (the gap between them starts a new row), so the halves are gathered over all rows
    uint32_t fixed20[2] = {0, 0};
    uint8_t digits[2][9] = {{0}};
    bool got[2] = {false, false};
    for (int row = 0; row < B.rows(); row++) {
        unsigned from = 0;
        while (from < B.n[row]) {
            const unsigned s = B.search(row, from, pat, 40);
            if (s >= B.n[row]) break;
            from = s + 1;
            if (B.n[row] < s + 40 + 84) break;                                  // 2 header bits and 40 data bits, 2 chips each
            uint8_t d[42];
            bool ok = true;
            for (unsigned i = 0; i < 42 && ok; i++) {
                const int a = B.bit(row, s + 40 + 2 * i), b = B.bit(row, s + 40 + 2 * i + 1);
                if (a == b) ok = false;
                else d[i] = (uint8_t)(a ? 0 : 1);
            }
            if (!ok || d[0] != 0) continue;                                    // header is [0, half]
            const int h = d[1];
            if (got[h]) continue;
            uint32_t f = 0;
            if (secplusHalf(d + 2, f, digits[h])) { fixed20[h] = f; got[h] = true; }
        }
    }
    if (!got[0] || !got[1]) return;
    // ternary digits, in the order of the reference: half 1 pairs and half 0 pairs
    const uint8_t* r1 = digits[0];
    const uint8_t* r2 = digits[1];
    const uint8_t rd[18] = {r2[8], r1[8], r2[4], r2[5], r2[6], r2[7], r1[4], r1[5], r1[6], r1[7], r2[0], r2[1], r2[2], r2[3], r1[0], r1[1], r1[2], r1[3]};
    uint32_t v = 0;
    for (int i = 0; i < 18; i++) v = v * 3 + rd[i];
    if (v >= (1u << 28)) return;                                        // out of the 28 bit range
    const uint32_t rolling = reverse28(v);
    const uint64_t fixed = (uint64_t)fixed20[0] << 20 | fixed20[1];
    const uint32_t remote = (uint32_t)(fixed & 0xFFFFFFFFu);
    const uint32_t button = (uint32_t)((fixed >> 32) & 0xFF);
    IsmReading R = mk("Secplus-v2", "Remote", decs((long)remote), "");
    R.add("Button", button, "", 0);
    R.add("Remote ID", remote, "", 0);
    R.fields.back().text = hexs("0x%08llX", remote);
    R.add("Fixed code", 0, "", 0);
    R.fields.back().text = hexs("0x%010llX", fixed);
    R.add("Rolling code (as received)", 0, "", 0);
    R.fields.back().text = hexs("0x%07llX", rolling);
    out.push_back(R);
}

} // namespace ism_detail
} // namespace dect2
