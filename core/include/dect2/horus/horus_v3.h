// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Horus Binary v3: a frame of 32, 48, 64, 96 or 128 bytes = CRC16-CCITT (little-endian, over the rest) + an ASN.1 UPER
// "Telemetry" record, zero padded. Written again from the published schema (horusdemodlib horusbinaryv3/HorusBinaryV3.asn1,
// LGPL-2.1, Project Horus) and X.691 (UPER); no horusdemodlib code is used (THIRD_PARTY.md).
#pragma once
#include "dect2/horus/horus_proto.h"

namespace dect2::horus {

constexpr int kV3Sizes[5] = {32, 48, 64, 96, 128};
constexpr int kV3MaxBytes = 128;

// The UPER Telemetry record (no CRC, trailing padding allowed) -> packet (kind 3). False when it is not a valid record.
bool decodeV3Uper(const uint8_t* p, int n, Packet& out);
// A v3 frame of n bytes (CRC first) -> packet. False when the CRC or the record fails.
bool parseV3(const uint8_t* p, int n, Packet& out);
// Any binary frame: 22 = v1, 32 = v2 (then v3), other v3 sizes = v3
bool parseFrame(const uint8_t* p, int n, const Tables& t, Packet& out);
// Packet -> UPER record: callsign, seq, time, position, altitude, and the optional speed, sats, temperature, battery
std::vector<uint8_t> encodeV3Uper(const Packet& p);
// Packet -> a frame of frameLen bytes with the CRC filled in (empty when the record does not fit)
std::vector<uint8_t> buildV3(const Packet& p, int frameLen);

} // namespace dect2::horus
