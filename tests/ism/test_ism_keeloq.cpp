// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// ISM remotes, the KeeLoq (HCS200) decoder (core/src/ism/ism_dec_keeloq.cpp).
//
//   1. a hand-made 66-bit frame: serial, hopping code (hex), button, battery and repeat fields
//   2. every button value 0 .. 15 comes back unchanged
//   3. the battery and repeat flags
//   4. the widest serial and an all-zero hopping code
//   5. the 12-pulse warm-up and the 66-bit length are both required
// All signals are simulated from the layout in rtl_433 hcs200.c: no recording of a KeeLoq remote was available.
#include "dect2/ism/ism_proto.h"
#include <cstdint>
#include <string>
#include <vector>
using namespace dect2;
#include "../common/test_util.h"

// the 66 bits in the order they are sent (LSB first within each field): hopping code 0-31, serial 32-59, S3 S0 S1 S2 at 60-63, battery low 64, repeat 65
static std::vector<int> bits66(uint32_t hop, uint32_t serial, int btn, int batteryLow, int repeat) {
    std::vector<int> b(66, 0);
    for (int k = 0; k < 32; k++) b[k] = (int)(hop >> k & 1);
    for (int j = 0; j < 28; j++) b[32 + j] = (int)(serial >> j & 1);
    b[60] = btn >> 3 & 1;   // S3
    b[61] = btn & 1;        // S0
    b[62] = btn >> 1 & 1;   // S1
    b[63] = btn >> 2 & 1;   // S2
    b[64] = batteryLow;
    b[65] = repeat;
    return b;
}

// the pulse train: 12 short pulses and a 4400 us gap (the warm-up), then each bit as a pulse, a short pulse for 1 and a long one for 0
static IsmTrain frame(const std::vector<int>& bits, bool warm = true) {
    IsmTrain t;
    if (warm) for (int i = 0; i < 12; i++) t.p.push_back({370.f, i == 11 ? 4400.f : 370.f});
    for (size_t i = 0; i < bits.size(); i++) t.p.push_back({bits[i] ? 370.f : 772.f, i + 1 == bits.size() ? 17500.f : 300.f});
    return t;
}

static const IsmReading* keeloq(const std::vector<IsmReading>& rs) {
    for (const auto& r : rs) if (r.model == "KeeLoq-HCS200") return &r;
    return nullptr;
}
static const IsmField* fieldOf(const IsmReading* r, const char* name) {
    if (r) for (const auto& f : r->fields) if (f.name == name) return &f;
    return nullptr;
}

int main() {
    // ---- 1. a hand-made frame
    {
        const auto rs_r = ismDecode(frame(bits66(0xDEADBEEF, 0x1234567, 5, 1, 0)));
        const IsmReading* r = keeloq(rs_r);
        CHECK(r != nullptr, "the frame decodes");
        if (r) {
            CHECK(r->id == "1234567", "serial %s", r->id.c_str());
            CHECK(r->battery == 0, "battery low: battery %d", r->battery);
            const IsmField* h = fieldOf(r, "Hopping code");
            CHECK(h && h->text == "DEADBEEF", "hopping code %s", h ? h->text.c_str() : "-");
            const IsmField* b = fieldOf(r, "Button");
            CHECK(b && b->value == 5, "button %g", b ? b->value : -1.0);
        }
    }

    // ---- 2. every button value
    int okBtn = 0;
    for (int btn = 0; btn < 16; btn++) {
        const auto rs_r = ismDecode(frame(bits66(0x0F0F0F0F, 0x0ABCDEF, btn, 0, 0)));
        const IsmReading* r = keeloq(rs_r);
        const IsmField* b = fieldOf(r, "Button");
        if (b && b->value == btn) okBtn++;
    }
    CHECK(okBtn == 16, "button values back: %d of 16", okBtn);

    // ---- 3. battery and repeat flags
    const auto rs_ok = ismDecode(frame(bits66(1, 2, 1, 0, 0)));
    const IsmReading* ok = keeloq(rs_ok);
    CHECK(ok && ok->battery == 1, "battery ok when bit 64 is 0");
    const auto rs_rep = ismDecode(frame(bits66(1, 2, 1, 0, 1)));
    const IsmReading* rep = keeloq(rs_rep);
    const IsmField* rf = fieldOf(rep, "Repeat");
    CHECK(rf && rf->value == 1, "repeat flag set");
    const IsmField* nrf = fieldOf(ok, "Repeat");
    CHECK(nrf && nrf->value == 0, "repeat flag clear");

    // ---- 4. the widest serial and an all-zero hopping code
    const auto rs_edge = ismDecode(frame(bits66(0, 0x0FFFFFFF, 0, 0, 0)));
    const IsmReading* edge = keeloq(rs_edge);
    CHECK(edge && edge->id == "FFFFFFF", "28-bit serial: %s", edge ? edge->id.c_str() : "-");
    const IsmField* zh = fieldOf(edge, "Hopping code");
    CHECK(zh && zh->text == "00000000", "zero hopping code");

    // ---- 5. the warm-up and the length are required
    CHECK(keeloq(ismDecode(frame(bits66(1, 2, 1, 0, 0), false))) == nullptr, "no warm-up, no frame");
    auto shortBits = bits66(1, 2, 1, 0, 0);
    shortBits.pop_back();
    CHECK(keeloq(ismDecode(frame(shortBits))) == nullptr, "65 bits are not a frame");
    auto longBits = bits66(1, 2, 1, 0, 0);
    longBits.push_back(0);
    CHECK(keeloq(ismDecode(frame(longBits))) == nullptr, "67 bits are not a frame");

    return testSummary("ism_keeloq");
}
