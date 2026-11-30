// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// dPMR CCH slow data field: the 18 bits in each voice superframe CCH (ETSI TS 102 658 V2.6.1).
// Bits are sent most significant first, so bit 17 comes first.
//   clause 5.5.29.1, communications mode 0012 (voice + slow data): two user bytes, each after its CONT flag
//     CONT(1) user byte(8) CONT(1) user byte(8)   CONT 0: user data continues after this byte, 1: it is the last
//   clause 5.5.29.2 and figure 11.3, modes 0102 and 0112 (type 1 / 2 data) and 1012 (voice and attached data):
//     RSVD(5) DP(2) FORMAT(4) CONT(1) LENGTH(6)   DP 11 data in this frame, 00 none; CONT 0 continues, 1 finishes
// Modes 0002 (voice), 1002 (packet data) and 1102 (MI_TYPE service) carry no slow fields decoded here.
#pragma once
#include "dect2/dpmr/dpmr_proto.h"
#include <cstdint>

namespace dect2 {
namespace dpmr {

struct SlowFields {
    bool userSlow = false;          // mode 0012: the two user bytes below are valid
    bool cont1 = false, cont2 = false;   // CONT flags (true = this byte ends the user data)
    uint8_t user1 = 0, user2 = 0;

    bool dataSlow = false;          // modes 0102, 0112, 1012: the data format fields below are valid
    int reserved = 0;               // RSVD, 5 bits
    int dp = 0;                     // data position: 0 no data in this frame, 3 data in this frame, 1 and 2 reserved
    int format = 0;                 // 4 bits, see slowFormatName
    bool dataEnds = false;          // CONT: true = data finishes at this frame
    int dataLength = 0;             // bytes of data in this frame, 6 bits
};

// the slow field for a communications mode; the mode decides which fields are valid
inline SlowFields slowFields(uint32_t sld, int commMode) {
    SlowFields f;
    sld &= 0x3FFFF;
    if (commMode == kVoiceSlow) {
        f.userSlow = true;
        f.cont1 = (sld >> 17) & 1;
        f.user1 = (uint8_t)((sld >> 9) & 0xFF);
        f.cont2 = (sld >> 8) & 1;
        f.user2 = (uint8_t)(sld & 0xFF);
    } else if (commMode == kData1 || commMode == kData2 || commMode == kVoiceData) {
        f.dataSlow = true;
        f.reserved = (int)((sld >> 13) & 0x1F);
        f.dp = (int)((sld >> 11) & 0x3);
        f.format = (int)((sld >> 7) & 0xF);
        f.dataEnds = (sld >> 6) & 1;
        f.dataLength = (int)(sld & 0x3F);
    }
    return f;
}

// the format names of clause 5.5.29.2, table 5.95
inline const char* slowFormatName(int f) {
    static const char* n[] = {"slow status text", "precoded message", "free text message", "short file transfer",
                              "user data 1", "user data 2", "user data 3", "user data 4"};
    return f >= 0 && f <= 7 ? n[f] : "reserved";
}

} // namespace dpmr
} // namespace dect2
