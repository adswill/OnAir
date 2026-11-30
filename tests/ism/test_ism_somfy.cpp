// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// ISM sensors, the Somfy RTS remote decoder (core/src/ism/ism_dec_somfy.cpp).
//
//   1. a frame built from the documented layout (seed, control, counter, address, scrambling, nibble checksum) decodes to its fields
//   2. every control code, the remote quirk (control 0xF, button in the seed) and the counter and address bytes
//   3. the nibble checksum gates the frame; both preambles (retransmission and first frame) are found
// All signals are simulated from the layout: no recording of a Somfy remote was used.
#include "dect2/ism/ism_proto.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
using namespace dect2;
#include "../common/test_util.h"

// the 7 plain bytes: seed, control << 4, counter (2), address (3, little endian); the nibble checksum is set here, then the bytes are scrambled
static std::vector<uint8_t> scramble(std::vector<uint8_t> b, bool goodChecksum) {
    uint8_t x = 0;
    for (int i = 0; i < 7; i++) x ^= (i == 1) ? (uint8_t)(b[1] & 0xF0) : b[i];
    b[1] = (uint8_t)((b[1] & 0xF0) | ((x & 0xF) ^ (x >> 4)));
    if (!goodChecksum) b[1] ^= 0x01;
    std::vector<uint8_t> s(7);
    s[0] = b[0];
    for (int i = 1; i < 7; i++) s[i] = (uint8_t)(b[i] ^ s[i - 1]);   // each byte XORed with the scrambled byte before it
    return s;
}

// preamble (retransmission: 49 bits of f0 f0 f0 f0 f0 ff 00; first frame: 25 bits of f0 f0 ff 00), then Manchester data: 1 = low then high
// (on the 604 us bit grid), 0 = high then low; frame ends with a gap longer than the reset limit
static IsmTrain frame(const std::vector<uint8_t>& plain, bool retransmission = true, bool goodChecksum = true) {
    const uint8_t longPre[7] = {0xF0, 0xF0, 0xF0, 0xF0, 0xF0, 0xFF, 0x00};
    const uint8_t firstPre[4] = {0xF0, 0xF0, 0xFF, 0x00};
    std::vector<int> bits;
    auto put = [&](uint8_t v, int n) { for (int i = 0; i < n; i++) bits.push_back(v >> (7 - i) & 1); };
    if (retransmission) { for (int i = 0; i < 6; i++) put(longPre[i], 8); bits.push_back(0); }
    else { for (int i = 0; i < 3; i++) put(firstPre[i], 8); bits.push_back(0); }
    const auto s = scramble(plain, goodChecksum);
    for (uint8_t v : s)
        for (int i = 7; i >= 0; i--) { const int d = v >> i & 1; bits.push_back(d ? 0 : 1); bits.push_back(d ? 1 : 0); }
    IsmTrain t; t.fsk = false;
    const float u = 604.f;
    size_t i = 0;
    while (i < bits.size() && !bits[i]) i++;
    while (i < bits.size()) {
        size_t a = i;
        while (i < bits.size() && bits[i]) i++;
        const float p = (float)(i - a) * u;
        a = i;
        while (i < bits.size() && !bits[i]) i++;
        t.p.push_back({p, (float)(i - a) * u + (i >= bits.size() ? 12000.f : 0.f)});
    }
    return t;
}

static const IsmReading* somfy(const std::vector<IsmReading>& rs) {
    for (const auto& r : rs) if (r.model == "Somfy-RTS") return &r;
    return nullptr;
}
static std::string text(const IsmReading* r, const char* name) {
    if (r) for (const auto& f : r->fields) if (f.name == name) return f.text;
    return "";
}
static double num(const IsmReading* r, const char* name) {
    if (r) for (const auto& f : r->fields) if (f.name == name) return f.value;
    return -1e9;
}

int main() {
    // ---- 1. a plain frame: Up (2), counter 0x0123, address 0x123456, seed 0x3A
    {
        const auto rs = ismDecode(frame({0x3A, 0x20, 0x01, 0x23, 0x56, 0x34, 0x12}));
        const IsmReading* r = somfy(rs);
        CHECK(r != nullptr, "plain frame not decoded");
        CHECK(r && r->id == "123456", "address: %s", r ? r->id.c_str() : "-");
        CHECK(r && r->kind == "Remote" && r->mic == "CHECKSUM", "kind and check");
        CHECK(text(r, "Control") == "Up", "control: %s", text(r, "Control").c_str());
        CHECK(text(r, "Seed") == "3a", "seed shown as hex: %s", text(r, "Seed").c_str());
        CHECK(std::fabs(num(r, "Counter") - 291) < 0.01, "counter 0x0123: %g", num(r, "Counter"));
        CHECK(std::fabs(num(r, "Retransmission") - 1) < 0.01, "retransmission preamble");
    }

    // ---- 2. every control code (names as the layout lists them; the codes 11 .. 14 are not named)
    const char* names[16] = {"?", "My", "Up", "My + Up", "Down", "My + Down", "Up + Down", "My + Up + Down",
                             "Prog", "Sun + Flag", "Flag", "?", "?", "?", "?", "?"};
    for (int c = 0; c < 16; c++) {
        if (c == 0xF) continue;   // the quirk, checked below
        const auto rs = ismDecode(frame({0x3A, (uint8_t)(c << 4), 0, 1, 0x56, 0x34, 0x12}));
        const IsmReading* r = somfy(rs);
        CHECK(r && text(r, "Control") == names[c], "control %d: %s", c, r ? text(r, "Control").c_str() : "not decoded");
    }

    // ---- 3. the remote quirk: control 0xF, the button is in the seed's low nibble
    const struct { uint8_t seed; const char* button; } quirk[] = {{0x95, "Stop"}, {0x96, "Up"}, {0x98, "Down"}, {0x9C, "Prog"}};
    for (const auto& q : quirk) {
        const auto rs = ismDecode(frame({q.seed, 0xF0, 0, 7, 0x56, 0x34, 0x12}));
        const IsmReading* r = somfy(rs);
        CHECK(r && text(r, "Control") == q.button, "quirk seed 0x%02x: %s", q.seed, r ? text(r, "Control").c_str() : "not decoded");
    }

    // ---- 4. counter and address bytes
    for (int k = 0; k < 16; k++) {
        const int counter = k * 4099 + 17;
        const unsigned addr = 0xABC000u + (unsigned)k * 0x111u;
        const std::vector<uint8_t> plain = {0x11, 0x40, (uint8_t)(counter >> 8), (uint8_t)counter,
                                            (uint8_t)addr, (uint8_t)(addr >> 8), (uint8_t)(addr >> 16)};
        const auto rs = ismDecode(frame(plain));
        const IsmReading* r = somfy(rs);
        char want[8]; std::snprintf(want, sizeof want, "%06X", addr);
        CHECK(r && std::fabs(num(r, "Counter") - counter) < 0.01 && r->id == want,
              "counter %d and address %s: %s", counter, want, r ? r->id.c_str() : "not decoded");
    }

    // ---- 5. the checksum gates the frame; the first-frame preamble decodes too
    CHECK(somfy(ismDecode(frame({0x3A, 0x20, 0x01, 0x23, 0x56, 0x34, 0x12}, true, false))) == nullptr, "a bad checksum must not decode");
    {
        const auto rs = ismDecode(frame({0x3A, 0x20, 0x01, 0x23, 0x56, 0x34, 0x12}, false));
        const IsmReading* r = somfy(rs);
        CHECK(r && std::fabs(num(r, "Retransmission")) < 0.01, "first-frame preamble: retransmission 0");
        CHECK(r && text(r, "Control") == "Up", "first-frame control");
    }
    return testSummary("ism_somfy");
}
