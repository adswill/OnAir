// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The pre-roll of a lock is at the scan's rate with the channel offHz from the centre. The live receiver is retuned onto the channel, so the
// pre-roll is mixed to baseband and brought to the receiver's rate (box average down, linear up): the decoder then hears the start of the call.
#pragma once
#include <cmath>
#include <algorithm>
#include <complex>
#include <vector>

namespace dect2 {
namespace fastscan {

inline std::vector<std::complex<float>> prerollForDecoder(const std::vector<std::complex<float>>& in, double inRate, double offHz, double outRate) {
    std::vector<std::complex<float>> out;
    if (in.empty() || inRate <= 0 || outRate <= 0) return out;
    std::vector<std::complex<float>> m(in.size());
    const double w = -2.0 * M_PI * offHz / inRate;
    for (size_t i = 0; i < in.size(); i++) m[i] = in[i] * std::complex<float>((float)std::cos(w * (double)i), (float)std::sin(w * (double)i));
    const double ratio = inRate / outRate;   // input samples per output sample
    const size_t nOut = (size_t)((double)m.size() / ratio);
    out.resize(nOut);
    for (size_t k = 0; k < nOut; k++) {
        const double a = (double)k * ratio, b = a + ratio;
        if (ratio > 1.0) {
            size_t i0 = (size_t)a, i1 = std::min(m.size(), std::max(i0 + 1, (size_t)b));
            std::complex<float> s = 0;
            for (size_t i = i0; i < i1; i++) s += m[i];
            out[k] = s / (float)(i1 - i0);
        } else {
            const size_t i0 = (size_t)a, i1 = std::min(m.size() - 1, i0 + 1);
            const float f = (float)(a - (double)i0);
            out[k] = m[i0] * (1 - f) + m[i1] * f;
        }
    }
    return out;
}

}  // namespace fastscan
}  // namespace dect2
