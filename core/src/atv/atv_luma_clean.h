// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Analog TV picture decoder: the luminance low-pass that follows the signal-to-noise ratio. Full video bandwidth on a clean signal; the
// cut-off comes down smoothly as the noise on the blanking level grows, so noise is removed and sharpness is only given up when it must be.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace dect2 {

// -3 dB cut-off (Hz) of the luminance low-pass for a video S/N in dB (1.0 of normalised video against the noise): none (above the video band)
// from 25 dB up, 2 MHz from 8 dB down, a smooth curve between
inline double atvLumaCutoffHz(double snrDb) {
    const double t = std::min(1.0, std::max(0.0, (25.0 - snrDb) / 17.0));
    return 5.5e6 - (t * t * (3.0 - 2.0 * t)) * 3.5e6;
}

// A Gaussian low-pass (-3 dB at fc) over x[0, len), in place. Returns false when the cut-off is too high to change anything.
inline bool atvLumaSmooth(float* x, size_t len, double fc, double fs) {
    fc = std::min(fc, 0.45 * fs);
    const double sg = 0.1325 * fs / fc;                  // standard deviation in samples: exp(-(2 pi f sg / fs)^2 / 2) = 1/sqrt 2 at fc
    if (sg < 0.3) return false;
    const int R = std::min(8, (int)std::ceil(3.0 * sg));
    if (len < (size_t)(2 * R + 2)) return false;
    float w[9];
    double sum = 0;
    for (int d = 0; d <= R; d++) { w[d] = (float)std::exp(-0.5 * d * d / (sg * sg)); sum += d ? 2.0 * w[d] : w[d]; }
    for (int d = 0; d <= R; d++) w[d] = (float)(w[d] / sum);
    thread_local std::vector<float> src;
    src.assign(x, x + len);
    const float* s = src.data();
    for (size_t k = (size_t)R; k + (size_t)R < len; k++) {
        float a = w[0] * s[k];
        for (int d = 1; d <= R; d++) a += w[d] * (s[k - (size_t)d] + s[k + (size_t)d]);
        x[k] = a;
    }
    return true;
}

}  // namespace dect2
