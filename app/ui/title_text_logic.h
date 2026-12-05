// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Title and subtitle in the mode list rows (issue #744): show both (default), only the title, or only the subtitle, and cut long text with an
// ellipsis instead of needing a wide window. No ImGui: the caller passes a function that measures a text, so a test can use a fixed width.
#pragma once
#include <functional>
#include <string>

namespace titletext {

enum Parts { Both = 0, TitleOnly = 1, SubOnly = 2 };
inline constexpr const char* kPrefKey = "modeRowText";   // stored int, same key in Settings (settings_table.h)

inline int clampParts(int v) { return v == TitleOnly || v == SubOnly ? v : Both; }
inline int nextParts(int v) { return (clampParts(v) + 1) % 3; }

using Measure = std::function<float(const std::string&)>;

// the longest start of utf8 that, with "..." appended, is at most maxW wide (cut on a character boundary); the text itself when it fits;
// "" when not even the ellipsis fits
inline std::string ellipsize(const std::string& utf8, float maxW, const Measure& w) {
    if (utf8.empty() || w(utf8) <= maxW) return utf8;
    static const std::string kEll = "\xE2\x80\xA6";   // U+2026
    if (w(kEll) > maxW) return std::string();
    size_t lo = 0, hi = utf8.size();   // largest cut in [0, size) that fits
    auto boundary = [&](size_t n) { while (n > 0 && (static_cast<unsigned char>(utf8[n]) & 0xC0) == 0x80) n--; return n; };
    while (lo < hi) {
        const size_t mid = boundary((lo + hi + 1) / 2);
        if (mid <= lo) break;
        if (w(utf8.substr(0, mid) + kEll) <= maxW) lo = mid; else hi = mid - 1;
    }
    return utf8.substr(0, lo) + kEll;
}

}  // namespace titletext
