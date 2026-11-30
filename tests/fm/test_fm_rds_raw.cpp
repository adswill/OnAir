// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// RDS groups no other view decodes (rds_raw.h): types 5, 6, 7, 9 and 13, the payload of an open data application announced in 3A,
// and the RDS2 name and radio text (the same decoder as on 57 kHz). Hand-built groups, no signal.
#include "dect2/fm/fm_rds.h"
#include <cstdint>
#include <cstdio>

using namespace dect2;
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: " __VA_ARGS__); printf("\n"); fails++; } } while (0)

static const uint16_t kPi = 0x4A21;
static const uint8_t kOk[4] = {0, 0, 0, 0};

static const RdsRaw* findRaw(const RdsDecoder& d, const char* group, int aid, int low) {
    for (const auto& r : d.info.raw)
        if (r.group == group && r.aid == aid && r.low == low) return &r;
    return nullptr;
}

static void testRaw() {
    RdsDecoder d;
    // 5A: block B bits 4-0 = 0x0A, payload in blocks C and D
    const uint16_t g5a[4] = {kPi, 0x5000 | 0x0A, 0x1234, 0xABCD};
    d.onGroup(g5a, kOk, 1.0);
    const RdsRaw* r = findRaw(d, "5A", -1, 0x0A);
    CHECK(r && r->hex == "1234 ABCD" && r->count == 1, "5A payload");
    // the same kind again: the latest payload and the count
    const uint16_t g5b[4] = {kPi, 0x5000 | 0x0A, 0x0F0F, 0x0001};
    d.onGroup(g5b, kOk, 2.0);
    r = findRaw(d, "5A", -1, 0x0A);
    CHECK(r && r->hex == "0F0F 0001" && r->count == 2, "5A repeat");
    // 6B: version B, block C is the PI, the payload is block D alone
    const uint16_t g6b[4] = {kPi, 0x6800 | 0x0800 | 0x03, kPi, 0x4142};
    d.onGroup(g6b, kOk, 3.0);
    r = findRaw(d, "6B", -1, 0x03);
    CHECK(r && r->hex == "4142" && r->count == 1, "6B payload");
    // 7A radio paging, 9A emergency warning, 13A paging
    const uint16_t g7a[4] = {kPi, 0x7000 | 0x11, 0x2222, 0x3333};
    d.onGroup(g7a, kOk, 4.0);
    r = findRaw(d, "7A", -1, 0x11);
    CHECK(r && r->hex == "2222 3333", "7A payload");
    const uint16_t g9a[4] = {kPi, 0x9000 | 0x05, 0x4455, 0x6677};
    d.onGroup(g9a, kOk, 5.0);
    r = findRaw(d, "9A", -1, 0x05);
    CHECK(r && r->hex == "4455 6677", "9A payload");
    const uint16_t g13a[4] = {kPi, 0xD000 | 0x02, 0x8899, 0xAABB};
    d.onGroup(g13a, kOk, 6.0);
    r = findRaw(d, "13A", -1, 0x02);
    CHECK(r && r->hex == "8899 AABB", "13A payload");
    // 3A announces AID 0x1234 on group type 11A (code 22 = 11 * 2 + version A); its payload comes in 11A groups
    const uint16_t g3a[4] = {kPi, 0x3000 | 22, 0x0000, 0x1234};
    d.onGroup(g3a, kOk, 7.0);
    const uint16_t g11a[4] = {kPi, 0xB000 | 0x03, 0x5555, 0x6666};
    d.onGroup(g11a, kOk, 8.0);
    r = findRaw(d, "11A", 0x1234, 0x03);
    CHECK(r && r->hex == "5555 6666" && r->count == 1, "ODA payload");
    // an 11A group of a type nobody announced is not kept
    const uint16_t g11other[4] = {kPi, 0xB000 | 0x04, 0x7777, 0x8888};
    d.onGroup(g11other, kOk, 9.0);
    CHECK(findRaw(d, "11A", -1, 0x04) == nullptr, "unannounced 11A kept");
}

static void testRds2Text() {
    // the station name "TESTFM  " in 0A groups (blocks D: two characters each), then the radio text "Hello world" in 2A groups
    RdsDecoder d;
    const char* ps = "TESTFM  ";
    for (int s = 0; s < 4; s++) {
        const uint16_t g[4] = {kPi, (uint16_t)(0x0000 | 0x0400 | 0x0140 | (8 | s)), 0xCDCD, (uint16_t)(ps[2 * s] << 8 | ps[2 * s + 1])};
        d.onGroup(g, kOk, 1.0 + s);
    }
    CHECK(d.ps.substr(0, 6) == "TESTFM", "RDS2 name, got '%s'", d.ps.c_str());
    const char* rt = "Hello world\r    ";
    for (int s = 0; s < 3; s++) {
        const uint16_t g[4] = {kPi, (uint16_t)(0x2000 | 0x0400 | 0x0140 | s), (uint16_t)(rt[4 * s] << 8 | rt[4 * s + 1]),
                               (uint16_t)(rt[4 * s + 2] << 8 | rt[4 * s + 3])};
        d.onGroup(g, kOk, 10.0 + s);
    }
    CHECK(d.rt == "Hello world", "RDS2 radio text, got '%s'", d.rt.c_str());
}

int main() {
    testRaw();
    testRds2Text();
    if (!fails) printf("test_fm_rds_raw: all checks passed\n");
    return fails ? 1 : 0;
}
