// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Pure helpers of the modulation quality (MER / EVM) meter's constellation plot: the ideal points of a PSK order and the number of symbols kept for the plot.
#pragma once
#include <cmath>
#include <complex>
#include <cstddef>
#include <vector>

namespace dect2::x40 {

constexpr size_t kMerSymbols = 2000;   // symbols kept for the constellation plot (the newest of the last measured block)

// Ideal points of an M-PSK constellation for the orders the meter measures (BPSK 2, QPSK 4, 8-PSK 8): unit amplitude at the angles 2 pi k / M, k = 0 .. M-1.
// Any other order gives no points.
inline std::vector<std::complex<float>> merIdealPsk(int M) {
    std::vector<std::complex<float>> p;
    if (M != 2 && M != 4 && M != 8) return p;
    const double kTau = 6.283185307179586476925286766559;
    for (int k = 0; k < M; k++) {
        const double a = kTau * k / M;
        p.emplace_back((float)std::cos(a), (float)std::sin(a));
    }
    return p;
}

// The newest n points of v, in the same order (all of them when there are no more than n).
inline std::vector<std::complex<float>> merLastSymbols(const std::vector<std::complex<float>>& v, size_t n) {
    if (v.size() <= n) return v;
    return std::vector<std::complex<float>>(v.end() - (std::ptrdiff_t)n, v.end());
}

} // namespace dect2::x40
