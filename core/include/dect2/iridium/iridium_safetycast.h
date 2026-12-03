// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Iridium SafetyCast (maritime safety information to ships, GMDSS), IMO MSC.1/Circ.1613/Rev.2.
//
// VERIFIED against the published manual: the message layer. Every EGC message is an address header of C codes (C0 ocean region,
// unused; C1 priority 0 routine / 1 safety / 2 urgency / 3 distress; C2 service code; C3 address; C4 repetition; C5 presentation,
// 00 = IA5), the TEXT OF MESSAGE in upper case, and the end marker NNNN. C2 codes: 00 all ships, 04 rectangular area, 13 coastal
// warning area, 14 shore-to-ship distress alert relay (circular), 24 circular area, 31 NAVAREA / METAREA, 34 SAR to a rectangle,
// 44 SAR to a circle. C3 layouts per C2 are in the manual's appendix 2 parts A to D.
//
// INFERRED, UNVERIFIED ON AIR: how the message is carried. The manual only says that the satellite sends it on an L-band channel to
// the ship's receiver; no public document (nor iridium-toolkit, whose README has no SafetyCast decoder) gives the burst framing.
// OnAir therefore looks for the message layer in the payload of short burst data packets (iridium_sbd.h), the one Iridium path that
// carries free text, with the SBD message counter standing in for the gateway's unique sequence number. The header separators
// (spaces or colons between the C codes) are not specified publicly either; both are accepted. The format facts of the SBD
// headers come from iridium-toolkit (muccc; see THIRD_PARTY.md for its licence status; no code copied).
#pragma once
#include "iridium_sbd.h"
#include <cstdint>
#include <string>
#include <vector>

namespace dect2 {

struct IridiumSafetyCast {
    bool valid = false;
    int c0 = 0, c1 = 0, c2 = 0, c4 = 0, c5 = 0;
    std::string c3;                  // address code as sent
    std::string priority;            // routine, safety, urgency, distress
    std::string service;             // short title of the service code
    int areaKind = 0;                // 0 all ships, 1 NAVAREA / METAREA, 2 coastal area, 3 rectangle, 4 circle
    std::string area;                // readable: "NAVAREA 08", "coastal 08 B A", "SW 60N 010W +30N +25E", "26S 054W r70 nm"
    double lat = 0, lon = 0;         // centre of a circle, south-west corner of a rectangle
    int radiusNm = 0, extLat = 0, extLon = 0;
    int msgId = -1;                  // sequence number (the SBD message counter), -1 when the packet had none
    bool test = false;               // the text says TEST MESSAGE
    std::string text;                // without the header and the NNNN
};

struct IridiumSafetyCastMsg {
    uint64_t serial = 0;
    double time = 0, freqHz = 0;
    int64_t wall = 0;
    bool downlink = true;
    int repeats = 0;                 // same message heard again
    IridiumSafetyCast m;
};

// Parses the message layer from text (header, text, NNNN). Anything that does not satisfy the manual's syntax is rejected.
IridiumSafetyCast iridiumParseSafetyCast(const std::string& s);
// Looks for it in the payload of an SBD packet that is not ACARS.
IridiumSafetyCast iridiumSafetyCastFromSbd(const IridiumSbd& sbd);

// 0 not SafetyCast, 1 new, 2 repeat of a listed message. Adds to list (newest last, at most max entries).
int iridiumSafetyCastIngest(std::vector<IridiumSafetyCastMsg>& list, uint64_t& serial, const IridiumIdaPacket& pk, const IridiumSbd& sbd, int64_t wall, size_t max = 200);

// Test signal: the message as an SBD packet (type 0x7608, message header with the counter).
std::vector<uint8_t> iridiumBuildSbdSafetyCast(int c1, int c2, const std::string& c3, int c4, const std::string& text, int msgId, bool colons = false);

} // namespace dect2
