// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// NXDN data shown in the UI: the emergency flag in the VCALL option octet, and the short data payload bytes as sent (zeros included).
#include "dect2/common/payload_hex.h"
#include "dect2/nxdn/nxdn_proto.h"
#include <cstdio>
#include <string>
#include <vector>
using namespace dect2;
#include "../common/test_util.h"

namespace {
// Writes `v` as `n` bits, MSB first, one bit per byte.
void putBits(std::vector<uint8_t>& bits, uint32_t v, int n) {
    for (int i = n - 1; i >= 0; i--) bits.push_back((v >> i) & 1);
}
} // namespace

int main() {
    // VCALL: type 8 bits, option 8 bits (bit 7 = emergency), call type 3, 5 spare, src 16, dst 16, cipher 2, key 6
    {
        std::vector<uint8_t> b;
        putBits(b, nxdn::kVcall, 8); putBits(b, 0x80, 8); putBits(b, 1, 3); putBits(b, 0, 5);
        putBits(b, 1234, 16); putBits(b, 5000, 16); putBits(b, 0, 2); putBits(b, 0, 6);
        nxdn::Msg m;
        CHECK(nxdn::parseMsg(b.data(), (int)b.size(), m), "VCALL parses");
        CHECK((m.option & 0x80) != 0, "emergency bit seen (option %d)", m.option);
        CHECK(m.src == 1234 && m.dst == 5000, "ids kept (%d -> %d)", m.src, m.dst);
        b.clear();
        putBits(b, nxdn::kVcall, 8); putBits(b, 0x00, 8); putBits(b, 1, 3); putBits(b, 0, 5);
        putBits(b, 1, 16); putBits(b, 2, 16); putBits(b, 0, 2); putBits(b, 0, 6);
        CHECK(nxdn::parseMsg(b.data(), (int)b.size(), m) && (m.option & 0x80) == 0, "no emergency when bit 7 is clear");
    }
    // SDCALL_DATA: type 8 bits, block 8 bits, then 8 payload bytes (one is 0x9C, one zero, one 'A')
    {
        const uint8_t pay[8] = {'H', 0x00, 0x9C, 'A', 0x01, 'Z', 0xFF, '!'};
        std::vector<uint8_t> b;
        putBits(b, nxdn::kSdData, 8); putBits(b, 2, 8);
        for (uint8_t x : pay) putBits(b, x, 8);
        nxdn::Msg m;
        CHECK(nxdn::parseMsg(b.data(), (int)b.size(), m), "SD_DATA parses");
        CHECK(m.body.size() == 10, "body is 10 bytes (got %zu)", m.body.size());
        for (int i = 0; i < 8 && (size_t)(2 + i) < m.body.size(); i++)
            CHECK((uint8_t)m.body[(size_t)(2 + i)] == pay[i], "payload byte %d is 0x%02X", i, (unsigned)pay[i]);
        CHECK(payloadBinary(0x9C) && payloadBinary(0x01) && payloadBinary(0xFF), "non-printable bytes are binary");
        CHECK(!payloadBinary(0x00) && !payloadBinary('H') && !payloadBinary(-1), "zero, printable and lost bytes are not binary");
        CHECK(payloadHex({0x48, 0x00, 0x9C, -1}) == "48 00 9C --", "hex view text (%s)", payloadHex({0x48, 0x00, 0x9C, -1}).c_str());
    }
    return testSummary("nxdn gap");
}
