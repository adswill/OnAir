// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Airband blacklist (#587): carriers the autonomous scanner never opens by itself. The user keeps the list in the airband screen and it is
// saved with the settings. Plain logic, no DSP and no UI, so it is tested on its own (tests/airband/test_airband_blacklist.cpp).
#pragma once
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace dect2 {

// One channel is 600 Hz wide for matching (the same tolerance the guard and the list use)
inline bool airbandBlocked(double freqHz, const std::vector<double>& list) {
    for (double b : list) if (std::abs(freqHz - b) < 600) return true;
    return false;
}

// "b1:" then the frequencies in Hz (one decimal) separated by ','. Only the airband's own ranges are kept on load: 118 - 137 MHz and
// 225 - 400 MHz. A damaged or out of range entry is skipped, the rest is kept.
inline std::string airbandBlacklistEncode(const std::vector<double>& v) {
    std::string o = "b1:";
    bool first = true;
    for (double f : v) {
        char b[32];
        snprintf(b, sizeof b, "%.1f", f);
        if (!first) o += ',';
        o += b;
        first = false;
    }
    return o;
}

inline std::vector<double> airbandBlacklistDecode(const std::string& s) {
    std::vector<double> out;
    if (s.compare(0, 3, "b1:") != 0) return out;
    size_t p = 3;
    while (p < s.size()) {
        size_t e = s.find(',', p);
        if (e == std::string::npos) e = s.size();
        const std::string item = s.substr(p, e - p);
        char* end = nullptr;
        const double f = std::strtod(item.c_str(), &end);
        const bool ok = end != item.c_str() && *end == '\0' &&
                        ((f >= 118e6 && f <= 137e6) || (f >= 225e6 && f <= 400e6));
        if (ok && !airbandBlocked(f, out)) out.push_back(f);
        p = e + 1;
    }
    return out;
}

} // namespace dect2
