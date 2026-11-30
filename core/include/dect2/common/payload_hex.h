// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Hex view of a data payload (short messages, packet data): used where the text would show dots for bytes that are not printable.
#pragma once
#include <string>
#include <vector>

namespace dect2 {

// One byte is "binary" when it is neither printable ASCII nor zero padding. -1 (a byte of a lost block) is not binary.
inline bool payloadBinary(int b) { return b > 0 && (b < 32 || b > 126); }

// The bytes as two hex digits each, separated by spaces; -1 (a lost block's byte) shows as "--".
inline std::string payloadHex(const std::vector<int>& bytes) {
    static const char* d = "0123456789ABCDEF";
    std::string s;
    for (size_t i = 0; i < bytes.size(); i++) {
        if (i) s += ' ';
        if (bytes[i] < 0) { s += "--"; continue; }
        s += d[(bytes[i] >> 4) & 15];
        s += d[bytes[i] & 15];
    }
    return s;
}

} // namespace dect2
