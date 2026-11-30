// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// dPMR CCH slow data fields: hand-built 18-bit values for clause 5.5.29.1 (voice + slow data) and
// clause 5.5.29.2 / figure 11.3 (data and voice + attached data), and a round trip through the CCH.
#include "dect2/dpmr/dpmr_slow.h"
#include "dect2/dpmr/dpmr_proto.h"
#include <cstdint>
#include <string>
using namespace dect2;
#include "../common/test_util.h"

int main() {
    // mode 0012: CONT 0, user byte 'A' (0x41), CONT 1, user byte 'B' (0x42)
    const uint32_t userSld = (0u << 17) | (0x41u << 9) | (1u << 8) | 0x42u;
    const dpmr::SlowFields u = dpmr::slowFields(userSld, dpmr::kVoiceSlow);
    CHECK(u.userSlow && !u.dataSlow, "voice + slow data is the user layout");
    CHECK(!u.cont1 && u.user1 == 0x41, "first byte 0x41 continues (CONT 0), got %02X", (unsigned)u.user1);
    CHECK(u.cont2 && u.user2 == 0x42, "second byte 0x42 ends the data (CONT 1), got %02X", (unsigned)u.user2);

    // mode 1012, figure 11.3 frame 3: RSVD 00000, DP 11, format 0011 (short file transfer), CONT 0, length 010100 (20 bytes)
    const uint32_t frame3 = (0u << 13) | (3u << 11) | (3u << 7) | (0u << 6) | 20u;
    const dpmr::SlowFields d3 = dpmr::slowFields(frame3, dpmr::kVoiceData);
    CHECK(d3.dataSlow && !d3.userSlow, "voice + attached data is the data layout");
    CHECK(d3.dp == 3, "DP 11 means data in this frame, got %d", d3.dp);
    CHECK(d3.format == 3 && std::string(dpmr::slowFormatName(d3.format)) == "short file transfer", "format 0011 is short file transfer");
    CHECK(!d3.dataEnds && d3.dataLength == 20, "frame 3 continues with 20 bytes, got %d", d3.dataLength);

    // figure 11.3 frame 4: DP 11, CONT 1 (data finishes), length 010000 (16 bytes)
    const uint32_t frame4 = (0u << 13) | (3u << 11) | (3u << 7) | (1u << 6) | 16u;
    const dpmr::SlowFields d4 = dpmr::slowFields(frame4, dpmr::kVoiceData);
    CHECK(d4.dataEnds && d4.dataLength == 16, "frame 4 finishes with 16 bytes (ends %d, len %d)", (int)d4.dataEnds, d4.dataLength);

    // type 1 data (0102) uses the same data layout; format 0100 is user data 1
    const uint32_t type1 = (0u << 13) | (0u << 11) | (4u << 7) | (0u << 6) | 0u;
    const dpmr::SlowFields t1 = dpmr::slowFields(type1, dpmr::kData1);
    CHECK(t1.dataSlow && t1.dp == 0, "type 1 data with DP 00 has no data in this frame");
    CHECK(std::string(dpmr::slowFormatName(t1.format)) == "user data 1", "format 0100 is user data 1");

    // mode 0002 (voice) carries no slow fields
    const dpmr::SlowFields v = dpmr::slowFields(userSld, dpmr::kVoice);
    CHECK(!v.userSlow && !v.dataSlow, "voice mode decodes no slow fields");

    // the same value through the CCH: cchBits and cchParse keep the mode and the 18 bits
    dpmr::Cch c;
    c.frame = 2; c.idPart = 0x456; c.commMode = dpmr::kVoiceSlow; c.version = 1; c.callType = dpmr::kGroup; c.slowData = userSld;
    uint8_t info[48];
    dpmr::cchBits(c, info);
    dpmr::Cch back;
    CHECK(dpmr::cchParse(info, back), "CCH with slow data parses");
    CHECK(back.commMode == dpmr::kVoiceSlow && back.slowData == userSld, "CCH keeps mode %d and slow data 0x%05X", back.commMode, (unsigned)back.slowData);
    const dpmr::SlowFields rt = dpmr::slowFields(back.slowData, back.commMode);
    CHECK(rt.user1 == 0x41 && rt.user2 == 0x42, "round trip gives 'A' and 'B'");

    return testSummary("dpmr slow data");
}
