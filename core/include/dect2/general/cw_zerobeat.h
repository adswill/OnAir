// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// CW zero beat for the General receiver: finds the strongest tone in the CW passband of a DC-centred spectrum frame and the channel retune that
// puts that tone on the CW pitch. Pure maths, tested by tests/general/test_cwzerobeat.cpp.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace dect2 {

constexpr double kZeroBeatMinProminenceDb = 6.0;   // the peak must stand this far over the median of its window, or it is noise

// Bin i of a DC-centred frame of n bins, binHz apart, is at (i - n/2) * binHz from the centre of the capture. Looks at the bins whose frequency
// lies in [loHz, hiHz] (from the capture centre) and returns the frequency of the strongest one, moved to the top of a parabola through it and its
// two neighbours (in dB). False when the window holds fewer than three bins or the peak does not stand minProminenceDb over the window median.
inline bool cwPeakHz(const float* dbfs, size_t n, double binHz, double loHz, double hiHz, double& outHz,
                     double minProminenceDb = kZeroBeatMinProminenceDb) {
    if (!dbfs || n < 3 || !(binHz > 0) || !std::isfinite(loHz) || !std::isfinite(hiHz) || hiHz < loHz) return false;
    const double centre = (double)n / 2.0;
    const long lo = std::max<long>(1, (long)std::ceil(loHz / binHz + centre));
    const long hi = std::min<long>((long)n - 2, (long)std::floor(hiHz / binHz + centre));
    if (hi - lo < 2) return false;
    long best = lo;
    for (long i = lo + 1; i <= hi; i++) if (dbfs[i] > dbfs[best]) best = i;
    std::vector<float> sorted(dbfs + lo, dbfs + hi + 1);
    std::nth_element(sorted.begin(), sorted.begin() + (long)sorted.size() / 2, sorted.end());
    if (!(dbfs[best] - sorted[sorted.size() / 2] >= (float)minProminenceDb)) return false;
    const double a = dbfs[best - 1], b = dbfs[best], c = dbfs[best + 1];
    const double denom = a - 2 * b + c;
    double delta = denom < 0 ? 0.5 * (a - c) / denom : 0;   // the vertex of the parabola, within half a bin of the strongest bin
    delta = std::clamp(delta, -0.5, 0.5);
    outHz = ((double)best + delta - centre) * binHz;
    return true;
}

// The channel offset from the dial after a zero beat. The channel moves onto the carrier, so the tone is heard at the pitch: for CW the audio is
// pitch + (carrier - channel), for CW-L pitch - (carrier - channel), and both give the pitch when the two frequencies are equal.
// peakFromCentreHz: the carrier from the capture centre; captureCentreFromDialHz: the capture centre from the dial.
inline double cwZeroBeatChannelHz(double peakFromCentreHz, double captureCentreFromDialHz) {
    return peakFromCentreHz + captureCentreFromDialHz;
}

}  // namespace dect2
