// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// RTCM 3 transport (RTCM 10403): a frame is the preamble 0xD3, six reserved zero bits, a 10-bit payload length, the payload and a CRC-24Q over everything before it.
// The CRC-24Q polynomial is 0x1864CFB (initial value 0, no reflection, no final xor); the CRC of "123456789" is 0xCDE703.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

namespace dect2::rtk {

inline uint32_t crc24q(const uint8_t* p, size_t n) {
    uint32_t c = 0;
    for (size_t i = 0; i < n; i++) {
        c ^= (uint32_t)p[i] << 16;
        for (int k = 0; k < 8; k++) { c <<= 1; if (c & 0x1000000u) c ^= 0x1864CFBu; }
    }
    return c & 0xFFFFFFu;
}

// The name of an RTCM 3 message type (what it carries), for the lists
inline std::string messageName(int m) {
    static const char* sys[] = {"GPS", "GLONASS", "Galileo", "SBAS", "QZSS", "BeiDou", "NavIC"};
    if (m >= 1071 && m <= 1137) {
        const int s = (m - 1071) / 10, t = (m - 1071) % 10;
        if (s <= 6 && t >= 1 && t <= 7) return std::string(sys[s]) + " MSM" + std::to_string(t) + (t >= 4 ? " observations" : " observations (low resolution)");
    }
    switch (m) {
    case 1001: return "GPS L1 observations"; case 1002: return "GPS L1 observations (extended)";
    case 1003: return "GPS L1/L2 observations"; case 1004: return "GPS L1/L2 observations (extended)";
    case 1005: return "Reference station position (ARP)"; case 1006: return "Reference station position (ARP) and antenna height";
    case 1007: return "Antenna descriptor"; case 1008: return "Antenna descriptor and serial number";
    case 1009: return "GLONASS L1 observations"; case 1010: return "GLONASS L1 observations (extended)";
    case 1011: return "GLONASS L1/L2 observations"; case 1012: return "GLONASS L1/L2 observations (extended)";
    case 1013: return "System parameters"; case 1019: return "GPS ephemeris"; case 1020: return "GLONASS ephemeris";
    case 1029: return "Text string"; case 1033: return "Receiver and antenna descriptors";
    case 1042: return "BeiDou ephemeris"; case 1044: return "QZSS ephemeris"; case 1045: return "Galileo F/NAV ephemeris"; case 1046: return "Galileo I/NAV ephemeris";
    case 1230: return "GLONASS code-phase biases";
    case 4072: return "Vendor message (u-blox proprietary)";
    default: break;
    }
    if (m >= 4001 && m <= 4095) return "Vendor message (proprietary)";
    return "Other message";
}

} // namespace dect2::rtk
