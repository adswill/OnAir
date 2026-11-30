// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// D-STAR data shown raw: a slow data block of a type the decoder does not name, and the header flag bytes 2 and 3.
#include "dect2/dstar/dstar_slow.h"
#include <cstdio>
#include <string>
using namespace dect2;
#include "../common/test_util.h"
#undef CHECK
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

int main() {
    const uint8_t blk[6] = {0x60, 0x41, 0x42, 0x43, 0x44, 0x45};
    CHECK(dstar::slowRawHex(blk) == "type 0x6: 60 41 42 43 44 45");
    const uint8_t f[3] = {0x40, 0x01, 0xFE};
    CHECK(dstar::flagBytesHex(f) == "01 FE");
    return testSummary("dstar_raw");
}
