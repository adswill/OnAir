// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Spectrum analyser markers (specan_ui.cpp): a click snaps to the highest bin near it, and the difference between two markers is
// frequency and level. Pure logic, tested in tests/app/test_specan_markers.cpp.
#pragma once
#include <cmath>
#include <cstddef>
#include <vector>

namespace specan_markers {

// how many bins either side of the clicked one a marker may move to reach the peak
inline constexpr long kSnapBins = 5;

// a marker: the frequency of its bin and the level there
struct Point {
    double hz = 0;
    float db = 0;
};

// The highest bin within radius bins of the bin nearest to wantHz (NaN bins are skipped; on a tie the nearer bin wins). False when
// wantHz falls outside the trace, so the caller keeps its marker where it was.
inline bool snapToPeak(const std::vector<float>& bins, double loHz, double binHz, double wantHz, long radius, Point& out) {
    if (bins.empty() || !(binHz > 0)) return false;
    const long n = (long)bins.size();
    const long centre = (long)std::lround((wantHz - loHz) / binHz);
    if (centre < 0 || centre >= n) return false;
    long best = -1;
    for (long d = 0; d <= radius; d++) {
        for (long k : {centre - d, centre + d}) {
            if (k < 0 || k >= n) continue;
            const float v = bins[(size_t)k];
            if (std::isnan(v)) continue;
            if (best < 0 || v > bins[(size_t)best]) best = k;
        }
    }
    if (best < 0) return false;
    out.hz = loHz + (double)best * binHz;
    out.db = bins[(size_t)best];
    return true;
}

// the difference from marker a to marker b: frequency (Hz) and level (dB)
struct Delta {
    double dHz = 0;
    float dDb = 0;
};

inline Delta delta(const Point& a, const Point& b) { return Delta{b.hz - a.hz, b.db - a.db}; }

}  // namespace specan_markers
