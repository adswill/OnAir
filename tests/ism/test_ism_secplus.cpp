// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// ISM remotes, the Security+ 2.0 decoder (core/src/ism/ism_dec_secplus.cpp).
//   1. a two-packet burst built from the documented layout: button, remote id, fixed code and rolling code as received
//   2. an illegal ternary digit (pair 11) in part 2 of one half: that half, and so the whole code, is not decoded
// The frames are built here from the layout in the decoder's header comment, not with the generator. All signals are simulated.
#include "dect2/ism/ism_gen.h"
#include "dect2/ism/ism_proto.h"
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>
using namespace dect2;
#include "../common/test_util.h"

namespace {

// 42 wire bits of one half: header [0, half], packet type 00, indicator 0x29 (order 0010, invert 1001), 30 payload bits (part k bit j at 3j + k)
std::vector<int> halfBits(int half, uint32_t fixed20, const int* d4) {
    std::vector<int> b = {0, half, 0, 0};
    for (int i = 7; i >= 0; i--) b.push_back(0x29 >> i & 1);
    int parts[3][10] = {{0}};
    for (int j = 0; j < 10; j++) parts[0][j] = (int)(fixed20 >> (19 - j)) & 1;
    for (int j = 0; j < 10; j++) parts[1][j] = (int)(fixed20 >> (9 - j)) & 1;
    for (int j = 0; j < 5; j++) { parts[2][2 * j] = d4[j] >> 1; parts[2][2 * j + 1] = d4[j] & 1; }
    for (int j = 0; j < 10; j++) for (int k = 0; k < 3; k++) b.push_back(parts[k][j]);
    return b;
}

// Manchester: 0 = chips 10, 1 = chips 01
std::vector<int> chipsOf(const std::vector<int>& bits) {
    std::vector<int> c;
    for (int x : bits) { c.push_back(x ? 0 : 1); c.push_back(x ? 1 : 0); }
    return c;
}

// one packet: 16 zero bits and 4 one bits, then the half
std::vector<int> packet(int half, uint32_t fixed20, const int* d4) {
    std::vector<int> d(16, 0);
    for (int i = 0; i < 4; i++) d.push_back(1);
    const std::vector<int> h = halfBits(half, fixed20, d4);
    d.insert(d.end(), h.begin(), h.end());
    return chipsOf(d);
}

// a burst: the two packets 33 chips apart, quiet before and after
std::vector<int> burst(const std::vector<int>& p0, const std::vector<int>& p1) {
    std::vector<int> c(60, 0);
    c.insert(c.end(), p0.begin(), p0.end());
    c.insert(c.end(), 33, 0);
    c.insert(c.end(), p1.begin(), p1.end());
    c.insert(c.end(), 60, 0);
    return c;
}

// OOK chips of 230 us as pulses and gaps
IsmTrain trainOf(const std::vector<int>& chips) {
    IsmTrain t;
    t.fsk = false;
    size_t i = 0;
    while (i < chips.size()) {
        size_t a = i;
        while (i < chips.size() && chips[i]) i++;
        const float p = (float)(i - a) * 230.f;
        a = i;
        while (i < chips.size() && !chips[i]) i++;
        t.p.push_back({p, (float)(i - a) * 230.f});
    }
    return t;
}

const IsmReading* secplus(const std::vector<IsmReading>& rs) {
    for (const auto& r : rs) if (r.model == "Secplus-v2") return &r;
    return nullptr;
}

std::string fieldText(const IsmReading& r, const std::string& name) {
    for (const auto& f : r.fields) if (f.name == name) return f.text;
    return "";
}

double fieldValue(const IsmReading& r, const std::string& name) {
    for (const auto& f : r.fields) if (f.name == name) return f.value;
    return -1;
}

uint32_t reverse28(uint32_t n) {
    uint32_t r = 0;
    for (int i = 0; i < 28; i++) { r = r << 1 | (n & 1); n >>= 1; }
    return r;
}

} // namespace

int main() {
    // fixed code 0x1A23456789: button 0x1A (bits 32 .. 39), remote id 0x23456789; half 0 holds the high 20 bits
    const uint32_t f0 = 0x1A234, f1 = 0x56789;
    const int d4a[5] = {0, 1, 2, 0, 1}, d4b[5] = {2, 1, 0, 2, 1};
    // the 18 ternary digits in the reference order: half 1 pairs (r2) and half 0 pairs (r1)
    // the 18 digits as a base 3 number must stay below 2^28 (the 28 bit rolling code): r2[8] is 1, not 2 (2 gives 335971177)
    const int r1[9] = {0, 2, 2, 1, 0, 1, 2, 0, 1}, r2[9] = {0, 2, 2, 1, 2, 1, 0, 2, 1};
    const int rd[18] = {r2[8], r1[8], r2[4], r2[5], r2[6], r2[7], r1[4], r1[5], r1[6], r1[7], r2[0], r2[1], r2[2], r2[3], r1[0], r1[1], r1[2], r1[3]};
    uint32_t v = 0;
    for (int i = 0; i < 18; i++) v = v * 3 + (uint32_t)rd[i];
    const uint32_t wantRolling = reverse28(v);

    {
        const auto rs = ismDecode(trainOf(burst(packet(0, f0, d4a), packet(1, f1, d4b))));
        const IsmReading* r = secplus(rs);
        CHECK(r != nullptr, "a clean burst decodes");
        if (r) {
            CHECK(fieldValue(*r, "Button") == 0x1A, "button 0x1A");
            CHECK(fieldValue(*r, "Remote ID") == (double)0x23456789u, "remote id 0x23456789");
            CHECK(fieldText(*r, "Fixed code") == "0x1A23456789", "fixed code 0x1A23456789");
            char want[32];
            snprintf(want, sizeof want, "0x%07X", (unsigned)wantRolling);
            CHECK(fieldText(*r, "Rolling code (as received)") == want, "rolling code as received");
        }
    }
    {
        const int bad[5] = {3, 1, 0, 2, 2};   // pair 11 is not a ternary digit
        CHECK(secplus(ismDecode(trainOf(burst(packet(0, f0, d4a), packet(1, f1, bad))))) == nullptr, "an illegal ternary digit must not decode");
    }
    return testSummary("ism_secplus");
}
