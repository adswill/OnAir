// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Hex view of DMR payloads whose field layout is not decoded: the PI header, the MBC header, USBD blocks and data packets
// with no printable text. Pure; nothing here keeps state.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>

namespace dect2 {
namespace dmr {

// "0A 1F 00" for the first maxBytes bytes, " ..." after them when more follow. Empty for no bytes.
inline std::string rawHex(const uint8_t* d, size_t n, size_t maxBytes = 16) {
    std::string s;
    const size_t k = n < maxBytes ? n : maxBytes;
    char b[8];
    for (size_t i = 0; i < k; ++i) {
        std::snprintf(b, sizeof b, "%s%02X", i ? " " : "", d[i]);
        s += b;
    }
    if (n > k) s += " ...";
    return s;
}

} // namespace dmr
} // namespace dect2
