// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// ISM sensors, the Davis Vantage Pro2 / Vue ISS decoder (core/src/ism/ism_dec_davis.cpp).
//
//   1. the CRC-16/CCITT check value and a hand-made frame
//   2. bit reversal: a frame sent MSB first (not reversed) is not accepted, the LSB-first frame is; a damaged byte is rejected
//   3. a round trip of every packet type, with an encoder written here (not the generator's)
//   4. over the air: a burst on each of the five EU hop channels inside one 2 Msps capture, 868.3 MHz dial
// All signals are simulated: no recording of a Davis station was available.
#include "dect2/ism/ism_gen.h"
#include "dect2/ism/ism_proto.h"
#include "dect2/ism/ism_rx.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
using namespace dect2;
#include "../common/test_util.h"

static uint8_t rev8(uint8_t x) { uint8_t r = 0; for (int j = 0; j < 8; j++) if (x >> j & 1) r |= (uint8_t)(0x80 >> j); return r; }

// aa aa aa aa cb 89 and the 10 bytes (with the CRC of bytes 0 .. 5 put in 6 and 7), each byte LSB first unless msbFirst
static IsmTrain frame(std::vector<uint8_t> b, bool msbFirst = false, bool goodCrc = true) {
    b.resize(10, 0xFF);
    const uint16_t c = ismCrc16(b.data(), 6, 0x1021, 0x0000);
    b[6] = (uint8_t)(c >> 8); b[7] = (uint8_t)c;
    if (!goodCrc) b[7] ^= 0x10;
    std::vector<int> bits;
    auto put = [&](uint8_t v) { for (int i = 0; i < 8; i++) bits.push_back(v >> (7 - i) & 1); };
    for (uint8_t v : {0xAA, 0xAA, 0xAA, 0xAA, 0xCB, 0x89}) put((uint8_t)v);
    for (uint8_t v : b) put(msbFirst ? v : rev8(v));
    bits.push_back(0);
    IsmTrain t; t.fsk = true;
    size_t i = 0;
    while (i < bits.size() && !bits[i]) i++;
    while (i < bits.size()) {
        size_t a = i;
        while (i < bits.size() && bits[i]) i++;
        const float p = (float)(i - a) * 52.083f;
        a = i;
        while (i < bits.size() && !bits[i]) i++;
        t.p.push_back({p, (float)(i - a) * 52.083f + (i >= bits.size() ? 300.f : 0.f)});
    }
    return t;
}

static const IsmReading* davis(const std::vector<IsmReading>& rs) {
    for (const auto& r : rs) if (r.model == "Davis-VantagePro2") return &r;
    return nullptr;
}
static bool field(const IsmReading* r, const char* name, double v, double tol) {
    if (!r) return false;
    for (const auto& f : r->fields) if (f.name == name) return std::fabs(f.value - v) <= tol;
    return false;
}

int main() {
    // ---- 1. CRC-16/CCITT (XMODEM) check value
    const uint8_t chk[9] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    CHECK(ismCrc16(chk, 9, 0x1021, 0x0000) == 0x31C3, "CRC-16 check value %04x", ismCrc16(chk, 9, 0x1021, 0x0000));
    {
        const auto rs = ismDecode(frame({0x82, 10, 255, 0x10, 0x2D}));   // type 8, id 3; temperature 0x102D >> 4 = 258 tenths F
        const IsmReading* r = davis(rs);
        CHECK(r != nullptr, "temperature frame not decoded");
        CHECK(r && r->id == "3" && r->battery == 1 && r->mic == "CRC", "id %s battery %d", r ? r->id.c_str() : "-", r ? r->battery : -9);
        CHECK(field(r, "Temperature (F)", 25.8, 0.01), "temperature F");
        CHECK(field(r, "Temperature", (25.8 - 32) / 1.8, 0.01), "temperature C");
        CHECK(field(r, "Wind speed", 10 * 1.609344, 0.01), "wind speed");
        CHECK(field(r, "Wind direction", 360.0, 0.01), "wind direction");
    }

    // ---- 2. bit reversal and the CRC gate
    CHECK(davis(ismDecode(frame({0x82, 10, 100, 0x10, 0x2D}, true))) == nullptr, "an MSB-first frame must not decode");
    CHECK(davis(ismDecode(frame({0x82, 10, 100, 0x10, 0x2D}, false, false))) == nullptr, "a bad CRC must not decode");
    CHECK(davis(ismDecode(frame({0x82, 10, 100, 0x10, 0x2D}))) != nullptr, "the LSB-first frame decodes");

    // ---- 3. every packet type
    struct Case { const char* what; std::vector<uint8_t> b; const char* field; double v; double tol; };
    const Case cases[] = {
        {"temperature 72.1 F", {0x80, 0, 0, (uint8_t)((721 * 16) >> 8), (uint8_t)(721 * 16)}, "Temperature (F)", 72.1, 0.01},
        {"temperature -12.3 F", {0x80, 0, 0, (uint8_t)(((-123) * 16) >> 8), (uint8_t)((-123) * 16)}, "Temperature (F)", -12.3, 0.01},
        {"humidity 55.5 %", {0xA0, 0, 0, (uint8_t)(555 & 0xFF), (uint8_t)((555 >> 8) << 4)}, "Humidity", 55.5, 0.01},
        {"wind gust 20 mph", {0x90, 8, 0, 20, 0}, "Wind gust", 20 * 1.609344, 0.01},
        {"rain 7 clicks", {0xE0, 0, 0, 7, 0}, "Rain clicks", 7, 0.01},
        {"rain rate 4 clicks/h", {0x50, 0, 0, 4, 0}, "Rain rate", 4 * 0.254, 0.01},
        {"solar 300 counts", {0x60, 0, 0, (uint8_t)((300 << 6) >> 8), (uint8_t)(300 << 6)}, "Solar radiation", 300 * 1.757936, 0.6},
        {"UV 5.0", {0x40, 0, 0, (uint8_t)((250 << 6) >> 8), (uint8_t)(250 << 6)}, "UV index", 5.0, 0.01},
        {"wind 128 raw", {0x80, 5, 128, 0, 0}, "Wind direction", 128 * 360.0 / 255.0, 0.5},
    };
    for (const auto& c : cases) {
        const auto rs = ismDecode(frame(c.b));   // kept alive: davis() points into it
        const IsmReading* r = davis(rs);
        CHECK(r != nullptr && field(r, c.field, c.v, c.tol), "%s: %s", c.what, r ? "wrong value" : "not decoded");
    }
    {
        const auto rs = ismDecode(frame({0x8F, 1, 1, 0x10, 0x00}));   // id 8, battery flag set
        const IsmReading* r = davis(rs);
        CHECK(r && r->id == "8" && r->battery == 0, "low battery id 8");
    }
    // transmitter ids 1 .. 8
    for (int id = 0; id < 8; id++) {
        const auto rs = ismDecode(frame({(uint8_t)(0x80 | id), 1, 1, 0x10, 0x00}));
        const IsmReading* r = davis(rs);
        CHECK(r && r->id == std::to_string(id + 1), "transmitter id %d", id + 1);
    }
    {   // the generator's frame
        IsmTx w; int kk;
        const auto rs = ismDecode(ismEncode(IsmTx::Davis, 0));
        const IsmReading* r = davis(rs);
        CHECK(r && ismTruthMatches(*r, &w, &kk) && w == IsmTx::Davis, "generator frame");
    }

    // ---- 4. over the air, each EU hop channel inside a wide capture (dial 868.3 MHz, 2 Msps, the radio's tuning offset -250 kHz)
    const double kRate = 2e6, kDial = -250e3;
    const double hop[5] = {868.0667e6, 868.2971e6, 868.5275e6, 868.1819e6, 868.4123e6};
    int heardAll = 0;
    for (int h = 0; h < 5; h++) {
        IsmGenConfig c;
        c.rate = kRate; c.dialOffsetHz = kDial; c.snrDb = 30; c.seed = 49;
        IsmGenDevice d; d.proto = IsmTx::Davis; d.offsetHz = hop[h] - 868.3e6; d.phase = 0.3; d.period = 2.5625;
        c.devs.push_back(d);
        IsmGenerator g(c);
        std::vector<cf32> x((size_t)(4.0 * kRate));
        g.generate(x.data(), x.size());
        IsmReceiver rx;
        rx.configure(kRate);
        rx.setSignalOffset(kDial);
        int good = 0, bad = 0;
        rx.setReadingTap([&](const IsmReading& rd, double) { if (ismTruthMatches(rd)) good++; else bad++; });
        for (size_t i = 0; i < x.size(); i += 65536) rx.feed(x.data() + i, std::min<size_t>(65536, x.size() - i));
        std::vector<cf32> z(65536, cf32(0, 0));
        rx.feed(z.data(), z.size());
        rx.flush();
        printf("  hop %.4f MHz: %d heard, %d wrong\n", hop[h] / 1e6, good, bad);
        CHECK(good >= 1 && bad == 0, "hop channel %.4f MHz: %d heard, %d wrong", hop[h] / 1e6, good, bad);
        heardAll += good >= 1;
    }
    CHECK(heardAll == 5, "channels heard: %d of 5", heardAll);
    return testSummary("ism_davis");
}
