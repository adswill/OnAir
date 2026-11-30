// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// GSM-R SI2ter extended neighbour list (44.018 10.5.2.22a): hand-built frames in the bit map 0 and the 1024 range formats, with the
// multiband reporting bits (0x70 of the first octet) set, read back to the ARFCNs. No signal.
#include "dect2/gsmr/gsmr_si.h"
using namespace dect2::gsmr;
#include "../common/test_util.h"
#include <vector>

// The 16 octets of the Cell Channel Description, placed at message index 3 - 18 of an SI2ter frame
static Frame23 si2terFrame(const uint8_t* cd16) {
    Frame23 f{};
    f[0] = 0x01; f[1] = 0x06; f[2] = (uint8_t)kSi2ter;   // L2 pseudo length, RR discriminator, message type
    for (int i = 0; i < 16; i++) f[(size_t)(3 + i)] = cd16[i];
    return f;
}

int main() {
    // bit map 0: ARFCN 1 (octet 15 bit 0), 5 (octet 15 bit 4), 124 (octet 0 bit 3); 0x70 set in octet 0 as well
    {
        uint8_t cd[16] = {};
        cd[0] = 0x78; cd[15] = 0x11;
        Bcch b;
        CHECK(parseBcch(si2terFrame(cd).data(), b) && b.type == kSi2ter, "bit map SI2ter parses");
        CHECK(b.hasExtList && !b.extUnparsed, "bit map SI2ter: extended list read");
        const std::vector<int> want{1, 5, 124};
        CHECK(b.extArfcns == want, "bit map SI2ter: ARFCNs 1, 5, 124");
    }
    // 1024 range format, one channel: W(1) = 955 in the 10 bits from bit 6 of octet 0; F0 not set; 0x70 set
    {
        uint8_t cd[16] = {};
        cd[0] = 0x83 | 0x70; cd[1] = 0xBB;
        std::vector<int> got;
        CHECK(decodeSi2terList(si2terFrame(cd).data(), got), "1024 range SI2ter (one channel) decodes");
        const std::vector<int> want{955};
        CHECK(got == want, "1024 range SI2ter (one channel): ARFCN 955");
    }
    // 1024 range format, two channels: W(1) = 955, W(2) = 100 in the 9 bits that follow, so the second ARFCN is 955 - 512 + 100 = 543
    {
        uint8_t cd[16] = {};
        cd[0] = 0x83 | 0x70; cd[1] = 0xBB; cd[2] = 0x32;
        Bcch b;
        CHECK(parseBcch(si2terFrame(cd).data(), b) && b.hasExtList && !b.extUnparsed, "1024 range SI2ter (two channels) read");
        const std::vector<int> want{543, 955};
        CHECK(b.extArfcns == want, "1024 range SI2ter (two channels): ARFCNs 543, 955");
    }
    return testSummary("gsmr si2ter");
}
