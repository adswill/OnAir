// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// TETRA SDS text: the user data of a simple text message (PID 0x02 or 0x09, EN 300 392-2 clause 29.5.2.3) decoded by its text coding scheme
// (table 29.29, clause 29.5.4.1): 0 the 7-bit alphabet (the GSM default alphabet, packed as TS 100 900 clause 6.1.2.1: septet n starts at
// bit 7n of the octet stream, least significant bit first, clause 29.5.4.2), 1 ISO/IEC 8859-1, 26 UCS-2 / UTF-16BE (no BOM, clause 29.5.4.1).
// Output is UTF-8. Other coding schemes are not decoded here: the caller shows the bytes as hex. Pure inline functions, no state.
#pragma once
#include "tetra_pdu.h"
#include <cstdint>
#include <string>
#include <vector>

namespace dect2::tetra {

namespace sdstext_detail {
// GSM default alphabet, code point per 7-bit value (0x1B is the escape to the extension table, 0 here)
inline const uint32_t kGsm7[128] = {
    0x40, 0xA3, 0x24, 0xA5, 0xE8, 0xE9, 0xF9, 0xEC, 0xF2, 0xC7, 0x0A, 0xD8, 0xF8, 0x0D, 0xC5, 0xE5,
    0x394, 0x5F, 0x3A6, 0x393, 0x39B, 0x3A9, 0x3A0, 0x3A8, 0x3A3, 0x398, 0x39E, 0, 0xC6, 0xE6, 0xDF, 0xC9,
    0x20, 0x21, 0x22, 0x23, 0xA4, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2A, 0x2B, 0x2C, 0x2D, 0x2E, 0x2F,
    0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3A, 0x3B, 0x3C, 0x3D, 0x3E, 0x3F,
    0xA1, 0x41, 0x42, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4A, 0x4B, 0x4C, 0x4D, 0x4E, 0x4F,
    0x50, 0x51, 0x52, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5A, 0xC4, 0xD6, 0xD1, 0xDC, 0xA7,
    0xBF, 0x61, 0x62, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6A, 0x6B, 0x6C, 0x6D, 0x6E, 0x6F,
    0x70, 0x71, 0x72, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7A, 0xE4, 0xF6, 0xF1, 0xFC, 0xE0,
};

// the extension table after an escape (0x1B); an unknown extension shows as a space
inline uint32_t gsm7Ext(int c) {
    switch (c) {
    case 0x0A: return 0x0C;
    case 0x14: return '^';
    case 0x28: return '{';
    case 0x29: return '}';
    case 0x2F: return '\\';
    case 0x3C: return '[';
    case 0x3D: return '~';
    case 0x3E: return ']';
    case 0x40: return '|';
    case 0x65: return 0x20AC;
    default: return ' ';
    }
}

inline void appendUtf8(std::string& o, uint32_t c) {
    if (c < 0x80) o.push_back((char)c);
    else if (c < 0x800) { o.push_back((char)(0xC0 | (c >> 6))); o.push_back((char)(0x80 | (c & 63))); }
    else if (c < 0x10000) { o.push_back((char)(0xE0 | (c >> 12))); o.push_back((char)(0x80 | ((c >> 6) & 63))); o.push_back((char)(0x80 | (c & 63))); }
    else { o.push_back((char)(0xF0 | (c >> 18))); o.push_back((char)(0x80 | ((c >> 12) & 63))); o.push_back((char)(0x80 | ((c >> 6) & 63))); o.push_back((char)(0x80 | (c & 63))); }
}

// a printable character, or '.' (the same rule as the 8 bit text)
inline void appendPrintable(std::string& o, uint32_t c) {
    if (c == '\n' || (c >= 32 && (c < 0x7F || c >= 0xA0))) appendUtf8(o, c);
    else o.push_back('.');
}

// the first `nbits` bits of b from `pos` as octets, MSB first as they are sent; a short last octet is padded with zeros
inline std::vector<uint8_t> bitsToOctets(const Bits& b, size_t pos, size_t nbits) {
    std::vector<uint8_t> d((nbits + 7) / 8, 0);
    for (size_t i = 0; i < nbits; i++) d[i / 8] |= (uint8_t)((b[pos + i] & 1) << (7 - i % 8));
    return d;
}
}  // namespace sdstext_detail

// Decode the text of a simple text message whose text coding scheme is `tcs` (the 7 bit value of table 29.29), from the `nbits` bits at
// `pos`. Returns false for a coding scheme that is not decoded here. 7-bit: floor(nbits / 7) characters; the zero septets at the end (octet
// padding, the "@" of the default alphabet) are dropped. UCS-2: floor(nbits / 16) units, a surrogate pair gives one code point, NUL is skipped.
inline bool decodeSdsText(const Bits& b, size_t pos, size_t nbits, int tcs, std::string& out) {
    using namespace sdstext_detail;
    out.clear();
    if (pos + nbits > b.size()) return false;
    if (tcs == 0) {                                        // 7-bit alphabet
        const std::vector<uint8_t> d = bitsToOctets(b, pos, nbits);
        const size_t n = nbits / 7;
        std::vector<int> s;
        for (size_t i = 0; i < n; i++) {
            const size_t bit = i * 7, byte = bit / 8;
            const int sh = (int)(bit % 8);
            int v = d[byte] >> sh;
            if (sh > 1 && byte + 1 < d.size()) v |= d[byte + 1] << (8 - sh);
            s.push_back(v & 0x7F);
        }
        while (!s.empty() && s.back() == 0) s.pop_back();  // octet padding
        for (size_t i = 0; i < s.size(); i++) {
            if (s[i] == 0x1B && i + 1 < s.size()) { appendPrintable(out, gsm7Ext(s[++i])); continue; }
            appendPrintable(out, kGsm7[s[i]]);
        }
        return true;
    }
    if (tcs == 1) {                                        // ISO/IEC 8859-1: one octet per character, the code point is the value
        const std::vector<uint8_t> d = bitsToOctets(b, pos, nbits / 8 * 8);
        for (uint8_t c : d) appendPrintable(out, c);
        return true;
    }
    if (tcs == 26) {                                       // ISO/IEC 10646 UCS-2 / UTF-16BE
        const size_t n = nbits / 16;
        std::vector<uint32_t> u;
        for (size_t i = 0; i < n; i++) {
            uint32_t v = 0;
            for (int k = 0; k < 16; k++) v = v << 1 | (b[pos + 16 * i + k] & 1);
            u.push_back(v);
        }
        for (size_t i = 0; i < u.size(); i++) {
            uint32_t c = u[i];
            if (c >= 0xD800 && c <= 0xDBFF && i + 1 < u.size() && u[i + 1] >= 0xDC00 && u[i + 1] <= 0xDFFF) {
                c = 0x10000 + ((c - 0xD800) << 10) + (u[i + 1] - 0xDC00);
                i++;
            }
            if (c != 0) appendPrintable(out, c);
        }
        return true;
    }
    return false;
}

}  // namespace dect2::tetra
