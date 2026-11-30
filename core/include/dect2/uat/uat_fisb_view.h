// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// What the FIS-B tab shows for a product payload. Text products show their text; everything else
// (products with no name or parser, binary such as NEXRAD or winds aloft) shows a hex view.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>

namespace dect2 {

// The products whose payload is text (METAR, TAF, AIRMET, SIGMET, G-AIRMET). Others are shown as hex.
inline bool uatFisbIsTextProduct(uint16_t productId) {
    return productId == 0 || productId == 1 || productId == 8 || productId == 10 || productId == 12;
}

// True when every octet is printable ASCII, or a line break or tab.
inline bool uatFisbIsPrintable(const uint8_t* d, size_t n) {
    for (size_t i = 0; i < n; i++) {
        const uint8_t c = d[i];
        if (c == '\r' || c == '\n' || c == '\t') continue;
        if (c < 0x20 || c >= 0x7F) return false;
    }
    return true;
}

// Hex view: 16 octets per line, each line starting with its offset.
inline std::string uatFisbHexView(const uint8_t* d, size_t n) {
    std::string s;
    char b[12];
    for (size_t i = 0; i < n; i++) {
        if (i % 16 == 0) {
            if (i) s += '\n';
            snprintf(b, sizeof b, "%04zX:", i);
            s += b;
        }
        snprintf(b, sizeof b, " %02X", d[i]);
        s += b;
    }
    return s;
}

// The text shown for a payload: the text itself for a text product that is printable, the hex view otherwise.
inline std::string uatFisbPayloadText(uint16_t productId, const uint8_t* d, size_t n) {
    if (!d || n == 0) return {};
    if (!uatFisbIsTextProduct(productId) || !uatFisbIsPrintable(d, n)) return uatFisbHexView(d, n);
    std::string t((const char*)d, n);
    while (!t.empty() && (t.back() == '\r' || t.back() == '\n' || t.back() == ' ')) t.pop_back();
    return t;
}

} // namespace dect2
