// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// GRAVES echoes per hour: pure bucketing, kept apart from the decoder so it can be tested on its own.
#pragma once
#include <algorithm>
#include <utility>
#include <vector>

namespace dect2::x40 {

// times: echo start times in seconds since the decoder started; nowS: the current time in the same clock. Returns (hour index, echo count) for the
// last 24 hour slots ending at the current hour, oldest first; empty hours are included with a count of zero. Hour index = floor(time / 3600).
inline std::vector<std::pair<double, double>> echoesPerHour(const std::vector<double>& times, double nowS) {
    const int cur = nowS > 0 ? (int)(nowS / 3600) : 0;
    const int first = std::max(0, cur - 23);
    std::vector<double> cnt((size_t)(cur - first + 1), 0.0);
    for (double t : times) {
        const int h = t > 0 ? (int)(t / 3600) : 0;
        if (h >= first && h <= cur) cnt[(size_t)(h - first)] += 1;
    }
    std::vector<std::pair<double, double>> out;
    for (size_t i = 0; i < cnt.size(); i++) out.push_back({(double)(first + (int)i), cnt[i]});
    return out;
}

} // namespace dect2::x40
