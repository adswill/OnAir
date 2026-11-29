// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// PilotAware P3i packet: the 24 byte payload and the radio frame around it.
// Facts (all from the public SoftRF source, software/firmware/source/SoftRF/src/protocol/radio/P3I.{h,cpp} and driver/radio/radiolib.cpp,
// Copyright (C) 2017-2026 Linar Yusupov, GPL-3.0-or-later; the CRC-8 table is from libraries/CRC/lib_crc.cpp, Lammert Bies):
//  869.525 MHz, 2-FSK 38.4 kbit/s, deviation 10 kHz (SV650 module). Frame: preamble 0xAA..., sync b4 2b, net ID (4 bytes, 0), length 0x18,
//  CRC seed 0x71, 24 payload bytes each XORed with a fixed 58 byte pattern, CRC-8 (x^8+x^2+x+1, seeded 0x71) over the 24 whitened bytes.
//  Payload: '$', ICAO 24 bit, longitude float32, latitude float32, altitude uint16 (metres, GNSS), track uint16 (degrees), 4 sequencer bytes,
//  speed uint16 (knots), aircraft type byte, XOR of all 24 bytes = 0. No vertical speed is sent. The aircraft type numbering is not documented
//  publicly beyond one example (0x1f = ground station), so the raw byte is shown.
#pragma once
#include <cstddef>
#include <cstdint>

namespace dect2::p3i {

constexpr int kPayload = 24;
constexpr int kAfterSync = 4 + 1 + 1 + kPayload + 1;   // net ID, length, seed, payload, CRC
constexpr double kBitRate = 38400.0, kDeviationHz = 10000.0;
constexpr uint8_t kSync0 = 0xb4, kSync1 = 0x2b, kSeed = 0x71, kLen = 0x18;

struct Packet {
    uint32_t icao = 0;
    double lat = 0, lon = 0;
    int altM = 0, trackDeg = 0, speedKt = 0, acType = 0;
    uint8_t msd[4] = {};
};

uint8_t crc8(const uint8_t* d, size_t n, uint8_t seed = kSeed);
// payload (24 bytes, not whitened) <-> Packet
bool parsePayload(const uint8_t* p, Packet& out);
void buildPayload(const Packet& in, uint8_t* p);
// frame bytes after the sync word (31 bytes) <-> Packet
bool parseFrame(const uint8_t* f, Packet& out);
void buildFrame(const Packet& in, uint8_t* f);

} // namespace dect2::p3i
