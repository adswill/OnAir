// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Noise-aware sharpening of one luma plane (AtvEnhancer, after the denoise and the scaling). Pure: no state, no UI.
// An unsharp mask on the 3x3 detail (picture minus its binomial blur). The strength falls as the measured noise sigma rises
// and is zero from kAtvSharpenLimit levels up, so noisy pictures are not sharpened. Coring: a detail smaller than the noise
// (0.8 sigma + 1 levels) is not boosted. Overshoot clamp: the result stays inside the range of the pixel and its 8 neighbours, so
// no halo appears at an edge.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace dect2 {

constexpr float kAtvSharpenLimit = 10.f;   // noise sigma (8 bit levels) at and above which no sharpening is added

// 1 with no noise, falling linearly to 0 at kAtvSharpenLimit.
inline float atvSharpenGain(float sigma) {
    return std::min(1.f, std::max(0.f, (kAtvSharpenLimit - sigma) / (kAtvSharpenLimit - 1.f)));
}

// src -> dst (w x h, 8 bit, no aliasing). amount: the detail gain at zero noise (0 = copy, about 0.75 is mild). sigma: the noise in levels.
inline void atvSharpenLuma(const uint8_t* src, uint8_t* dst, int w, int h, float sigma, float amount) {
    if (!src || !dst || w < 1 || h < 1) return;
    const float k = amount * atvSharpenGain(sigma);
    const float core = 0.8f * sigma + 1.f;
    for (int y = 0; y < h; y++) {
        const uint8_t* r0 = &src[(size_t)std::max(0, y - 1) * w];
        const uint8_t* r1 = &src[(size_t)y * w];
        const uint8_t* r2 = &src[(size_t)std::min(h - 1, y + 1) * w];
        uint8_t* d = &dst[(size_t)y * w];
        for (int x = 0; x < w; x++) {
            const int xl = std::max(0, x - 1), xr = std::min(w - 1, x + 1);
            const int c = r1[x];
            const int a0 = r0[xl], a1 = r0[x], a2 = r0[xr], b0 = r1[xl], b2 = r1[xr], c0 = r2[xl], c1 = r2[x], c2 = r2[xr];
            if (k <= 0.f) { d[x] = (uint8_t)c; continue; }
            const float blur = (float)(a0 + 2 * a1 + a2 + 2 * b0 + 4 * c + 2 * b2 + c0 + 2 * c1 + c2) * (1.f / 16.f);
            const float det = (float)c - blur;
            const float ad = std::fabs(det);
            const float cored = ad <= core ? 0.f : (det > 0 ? ad - core : core - ad);
            const int lo = std::min(std::min(std::min(a0, a1), std::min(a2, b0)), std::min(std::min(b2, c0), std::min(c1, c2)));
            const int hi = std::max(std::max(std::max(a0, a1), std::max(a2, b0)), std::max(std::max(b2, c0), std::max(c1, c2)));
            const float v = (float)c + k * cored;
            d[x] = (uint8_t)std::min(255.f, std::max(0.f, std::min((float)std::max(hi, c), std::max((float)std::min(lo, c), v)) + 0.5f));
        }
    }
}

} // namespace dect2
