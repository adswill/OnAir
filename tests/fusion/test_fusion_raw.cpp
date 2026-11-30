// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Yaesu Fusion data shown raw: the slow data chunks as hex, and GPS block bytes after the lat/lon/model fields.
// The GPS block is built as in test_fusion_gps.cpp (simulated; the YSFGateway layout).
#include "dect2/fusion/fusion_gps.h"
#include "dect2/fusion/fusion_slow.h"
#include <cstdio>
#include <string>
#include <vector>
using namespace dect2::fusion;
#include "../common/test_util.h"
#undef CHECK
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

static std::vector<uint8_t> block(int laDeg, int laMin, int laFrac, bool north, int loDeg, int loMin, int loFrac, bool east, uint8_t model) {
    std::vector<uint8_t> b(20, 0x20);
    b[1] = 0x47; b[2] = 0x64; b[4] = model;
    const int latH = north ? 5 : 3;
    b[5] = (uint8_t)(0x30 | (laDeg / 10)); b[6] = (uint8_t)(0x30 | (laDeg % 10));
    b[7] = (uint8_t)(0x30 | (laMin / 10)); b[8] = (uint8_t)((latH << 4) | (laMin % 10));
    const int loRangeHigh = loDeg < 10 || loDeg >= 100 ? 5 : 3;
    b[9] = (uint8_t)((loRangeHigh << 4) | (laFrac / 10)); b[10] = (uint8_t)(((east ? 3 : 5) << 4) | (laFrac % 10));
    if (loDeg < 10) b[11] = (uint8_t)(0x76 + loDeg); else if (loDeg >= 110) b[11] = (uint8_t)(0x26 + loDeg - 110); else if (loDeg >= 100) b[11] = (uint8_t)(0x6C + loDeg - 100); else b[11] = (uint8_t)(0x26 + loDeg - 10);
    b[12] = loMin >= 10 ? (uint8_t)(0x26 + loMin - 10) : (uint8_t)(0x58 + loMin);
    b[13] = (uint8_t)(0x1C + loFrac);
    b[14] = 0x03;
    uint8_t c = 0; for (int i = 0; i <= 14; i++) c = (uint8_t)(c + b[i]);
    b[15] = c;
    return b;
}

// the same block with `extra` bytes before the end mark (and a new checksum)
static std::vector<uint8_t> withExtra(std::vector<uint8_t> b, std::vector<uint8_t> extra) {
    b.resize(14);
    b.insert(b.end(), extra.begin(), extra.end());
    b.push_back(0x03);
    uint8_t c = 0; for (uint8_t x : b) c = (uint8_t)(c + x);
    b.push_back(c);
    return b;
}

int main() {
    std::string hex[13]; bool have[13] = {};
    CHECK(slowHexJoin(hex, have).empty());
    hex[0] = "41 42"; have[0] = true; hex[2] = "43"; have[2] = true;
    CHECK(slowHexJoin(hex, have) == "41 42 | -- | 43");

    auto b = withExtra(block(54, 41, 25, true, 25, 16, 50, true, 0x25), {0x11, 0x22, 0x33, 0x44});
    YsfGps g = ysfGpsParse(b.data(), (int)b.size());
    CHECK(g.ok);
    CHECK(g.extraHex == "11 22 33 44");
    b = withExtra(block(54, 41, 25, true, 25, 16, 50, true, 0x25), {});
    g = ysfGpsParse(b.data(), (int)b.size());
    CHECK(g.ok);
    CHECK(g.extraHex.empty());
    return testSummary("fusion_raw");
}
