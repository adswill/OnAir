// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// D-STAR data the decoder does not name, shown raw: a slow data block of a type it does not decode, and header flag bytes 2 and 3.
// No field layout is assumed; the bytes are hex with their names.
#pragma once
#include <cstdint>
#include <cstdio>
#include <string>
#include "dect2/common/str.h"

namespace dect2::dstar {

// One slow data block (six bytes, type in the high nibble of the first) as "type 0xN: xx xx xx xx xx xx".
inline std::string slowRawHex(const uint8_t b[6]) {
    char t[16];
    snprintf(t, sizeof t, "type 0x%X: ", (unsigned)(b[0] >> 4));
    return t + dect2::str::toHex(b, 6, true, ' ');
}

// The header flag bytes 2 and 3 (flag byte 1 is decoded as text), as hex.
inline std::string flagBytesHex(const uint8_t f[3]) {
    return dect2::str::toHex(f + 1, 2, true, ' ');
}

} // namespace dect2::dstar
