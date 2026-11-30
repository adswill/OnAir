// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Decoded fields of the MBC header and the USBD block. Sources: ETSI TS 102 361-1 clause 7.4 (MBC header, figure 7.11; the
// 16 bit CRC sits after the ten information octets), table 9.9 (the CSBK layout the header shares: LB, PF, CSBKO, FID),
// table 9.43 (LB), table 9.25 (PF), clause 8.2.3.1 (USBD, figure 8.21) and table 9.55 (Service Type, 4 bits).
// The MBC data octets and the USBD payload are shown as hex: their layouts are in TS 102 361-4 and depend on the feature.
// Pure; nothing here keeps state.
#pragma once
#include "dect2/dmr/dmr_raw.h"
#include <cstdint>
#include <cstdio>
#include <string>

namespace dect2 {
namespace dmr {

struct MbcHeader {
    int lastBlock;     // LB, octet 0 bit 7: 0 = MBC header or continuation block (table 9.43)
    int protectFlag;   // PF, octet 0 bit 6: reserved, shall be 0 (table 9.25)
    int opcode;        // CSBKO, octet 0 bits 5 to 0 (table 9.44; values in TS 102 361-4 table B.1)
    int fid;           // FID, octet 1 (table 9.9)
};

// d: the ten information octets of an MBC header block (CRC excluded)
inline MbcHeader mbcHeaderDecode(const uint8_t* d) {
    MbcHeader h;
    h.lastBlock = d[0] >> 7 & 1;
    h.protectFlag = d[0] >> 6 & 1;
    h.opcode = d[0] & 0x3F;
    h.fid = d[1];
    return h;
}

// "MBC header opcode 0x30, FID 0x00, LB 0, PF 0, data 01 02 03 04 05 06 07 08": octets 2 to 9 as hex
inline std::string mbcHeaderText(const uint8_t* d) {
    const MbcHeader h = mbcHeaderDecode(d);
    char b[96];
    std::snprintf(b, sizeof b, "MBC header opcode 0x%02X, FID 0x%02X, LB %d, PF %d, data ", h.opcode, h.fid, h.lastBlock, h.protectFlag);
    return std::string(b) + rawHex(d + 2, 8);
}

// Service Type: the upper four bits of octet 0 (table 9.55). The same nibble leads the poll PDUs of TS 102 361-4 clause 6.6.11.
inline int usbdServiceType(const uint8_t* d) { return d[0] >> 4; }

// table 9.55: 0000 LIP, 0001 to 0111 reserved, 1000 to 1111 manufacturer specific services 1 to 8
inline std::string usbdServiceName(int serviceType) {
    if (serviceType == 0) return "LIP";
    if (serviceType < 8) return "reserved";
    return "manufacturer service " + std::to_string(serviceType - 7);
}

// "USBD LIP, raw 00 11 ..." : the service type is named, the whole ten octets stay as hex
inline std::string usbdText(const uint8_t* d) {
    return "USBD " + usbdServiceName(usbdServiceType(d)) + ", raw " + rawHex(d, 10);
}

} // namespace dmr
} // namespace dect2
