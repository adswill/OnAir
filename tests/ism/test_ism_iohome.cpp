// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// ISM sensors, the io-homecontrol clear-header decoder (core/src/ism/ism_dec_iohome.cpp).
//   1. the CRC-16/KERMIT check value of "123456789" (0x2189), with a test-local implementation
//   2. frames built from the documented layout (bits written out as the note gives them), through the train level
//   3. a bad CRC, a bad stop bit, a missing FF 33 marker and a frame shorter than the header are all rejected
// All signals are synthetic: no io-homecontrol recording was available.
#include "dect2/ism/ism_gen.h"
#include "dect2/ism/ism_proto.h"
#include <cstdint>
#include <string>
#include <vector>
using namespace dect2;
#include "../common/test_util.h"

static uint16_t crcKermitRef(const uint8_t* m, unsigned n) {
    uint16_t c = 0;
    for (unsigned i = 0; i < n; i++) {
        c ^= m[i];
        for (int j = 0; j < 8; j++) c = (c & 1) ? (uint16_t)((c >> 1) ^ 0x8408) : (uint16_t)(c >> 1);
    }
    return c;
}

// The air bits: a leading 1, eight bytes of 0x55 (alternating), "0 11111111 1 0 11001100 1" (FF 33), then each byte as a UART frame
// (start bit 0, LSB first, stop bit 1), then the CRC of the frame (least significant byte first). Pulses at 38.4 kbit/s.
static IsmTrain iohFrame(std::vector<uint8_t> f, bool badCrc = false, bool badStop = false, bool noMarker = false) {
    const uint16_t c = crcKermitRef(f.data(), (unsigned)f.size());
    f.push_back((uint8_t)(c & 0xFF));
    f.push_back((uint8_t)(c >> 8));
    if (badCrc) f.back() ^= 0x01;
    std::vector<int> bits = {1};
    for (int k = 0; k < 8; k++) for (int i = 0; i < 8; i++) bits.push_back(i & 1);
    const std::string marker = noMarker ? "01010101010101010101" : "01111111110110011001";
    for (char ch : marker) bits.push_back(ch - '0');
    for (size_t k = 0; k < f.size(); k++) {
        bits.push_back(0);
        for (int i = 0; i < 8; i++) bits.push_back(f[k] >> i & 1);
        bits.push_back(badStop && k == 0 ? 0 : 1);
    }
    bits.push_back(0);
    bits.push_back(0);
    const float w = 26.04f;
    IsmTrain t;
    t.fsk = true;
    size_t i = 0;
    while (i < bits.size()) {
        size_t a = i;
        while (i < bits.size() && bits[i]) i++;
        const float p = (float)(i - a) * w;
        a = i;
        while (i < bits.size() && !bits[i]) i++;
        t.p.push_back({p, (float)(i - a) * w + (i >= bits.size() ? 300.f : 0.f)});
    }
    return t;
}

static const IsmReading* iohome(const std::vector<IsmReading>& rs) {
    for (const auto& r : rs) if (r.model == "io-homecontrol") return &r;
    return nullptr;
}

static std::string field(const IsmReading& r, const char* name) {
    for (const auto& f : r.fields) if (f.name == name) return f.text.empty() ? std::to_string((long)f.value) : f.text;
    return "(missing)";
}

int main() {
    // 1. CRC-16/KERMIT check value
    const uint8_t chk[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    CHECK(crcKermitRef(chk, 9) == 0x2189, "CRC-16/KERMIT check value");

    // 2. one-way frame, ack capable, 3 data bytes: CTRL0 0x20 | size 11
    const std::vector<uint8_t> oneWay = {0x2B, 0x11, 0x01, 0x02, 0x03, 0x0A, 0x0B, 0x0C, 0x20, 0x01, 0x02, 0x03};
    const auto rs = ismDecode(iohFrame(oneWay));
    const IsmReading* r = iohome(rs);
    CHECK(r != nullptr, "a good one-way frame decodes");
    if (r) {
        CHECK(r->id == "0A0B0C" && r->mic == "CRC", "source node ID is the reading's ID, CRC checked");
        CHECK(field(*r, "Protocol mode") == "one-way", "CTRL0 bit 5: one-way");
        CHECK(field(*r, "Size") == "11", "CTRL0 size 11");
        CHECK(field(*r, "Ack capable") == "1" && field(*r, "Protocol version") == "1", "CTRL1 bits");
        CHECK(field(*r, "Destination") == "010203", "destination node ID, bytes 2 to 4");
        CHECK(field(*r, "Source") == "0A0B0C", "source node ID, bytes 5 to 7");
        CHECK(field(*r, "Command") == "20", "command ID, byte 8");
        CHECK(field(*r, "Data (encrypted or authenticated, not decrypted)") == "010203", "data shown as hex");
    }

    // 3. two-way frame with no data (the shortest frame: size 8)
    const auto rs_r2 = ismDecode(iohFrame({0x08, 0x00, 0x01, 0x00, 0x00, 0x02, 0x00, 0x00, 0x21}));
    const auto r2 = iohome(rs_r2);
    CHECK(r2 && field(*r2, "Protocol mode") == "two-way", "two-way frame decodes");
    CHECK(r2 && field(*r2, "Data (encrypted or authenticated, not decrypted)") == "none", "no data shows none");

    // 4. the longest frame: 21 data bytes, size 29, 32 bytes in all
    std::vector<uint8_t> longest = {0x1D, 0x00, 0x01, 0x00, 0x00, 0x02, 0x00, 0x00, 0x30};
    for (int k = 0; k < 21; k++) longest.push_back((uint8_t)(0xA0 + k));
    const auto rs_r3 = ismDecode(iohFrame(longest));
    const auto r3 = iohome(rs_r3);
    CHECK(r3 && field(*r3, "Data (encrypted or authenticated, not decrypted)").size() == 42, "21 data bytes shown as 42 hex digits");

    // 5. rejected: bad CRC, bad stop bit, no FF 33 marker, a frame shorter than the header and CRC (size 5 gives 8 bytes)
    CHECK(iohome(ismDecode(iohFrame(oneWay, true))) == nullptr, "a bad CRC is rejected");
    CHECK(iohome(ismDecode(iohFrame(oneWay, false, true))) == nullptr, "a bad stop bit is rejected");
    CHECK(iohome(ismDecode(iohFrame(oneWay, false, false, true))) == nullptr, "no FF 33 marker is rejected");
    CHECK(iohome(ismDecode(iohFrame({0x05, 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06}))) == nullptr, "a frame shorter than the header is rejected");

    return testSummary("ism_iohome");
}
