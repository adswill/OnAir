// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Response packet header (ETSI TS 102 361-1 clause 9.2.4, table 9.13: Class 2 bits, Type 3 bits, Status 3 bits in the last octet of the header
// block, after the blocks-to-follow octet). The meaning of each Class / Type pair is table 8.3 of the same clause; the Status is the sequence
// number carried for that pair (NI, FSN or VI in table 8.3), shown as a number.
#pragma once
#include <cstdint>
#include <string>

namespace dect2 {
namespace dmr {

struct ResponseHead {
    int cls = 0;     // 0 ACK, 1 NACK, 2 SACK (table 8.3)
    int type = 0;    // reason within the class
    int status = 0;  // sequence number field, 3 bits
};

inline ResponseHead responseHead(uint8_t octet) {
    return ResponseHead{(octet >> 6) & 3, (octet >> 3) & 7, octet & 7};
}

// Name of a Class / Type pair from table 8.3, or nullptr for a pair the table does not list.
inline const char* responseMeaning(int cls, int type) {
    if (cls == 0 && type == 1) return "ACK, all blocks received";
    if (cls == 1) {
        switch (type) {
        case 0: return "NACK, illegal format";
        case 1: return "NACK, packet CRC failed";
        case 2: return "NACK, recipient memory full";
        case 3: return "NACK, FSN out of sequence";
        case 4: return "NACK, undeliverable";
        case 5: return "NACK, packet out of sequence";
        case 6: return "NACK, invalid user disallowed";
        default: return nullptr;
        }
    }
    if (cls == 2 && type == 0) return "SACK, selective retry";
    return nullptr;
}

// One line for the message list: the meaning and the status field, or the raw class / type / status for an unlisted pair.
inline std::string responseText(const ResponseHead& r) {
    const char* m = responseMeaning(r.cls, r.type);
    if (m) return std::string(m) + " (status " + std::to_string(r.status) + ")";
    return "response class " + std::to_string(r.cls) + ", type " + std::to_string(r.type) + ", status " + std::to_string(r.status);
}

}  // namespace dmr
}  // namespace dect2
