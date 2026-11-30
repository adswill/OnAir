// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Analogue TV 3-D comb: see dect2/atv/atv_comb3d.h.
#include "dect2/atv/atv_comb3d.h"
#include <algorithm>

namespace dect2 {

void atvComb3DChroma(const float* cur, const float* back, const float* comb2d, size_t n, float noiseVar, float floorVar, float* out, int half) {
    const size_t h = (size_t)std::max(0, half);
    // the 3-D chroma of each sample, and where it disagrees with the 2-D comb: for a still picture the two agree (the luminance cancels)
    for (size_t k = 0; k < n; k++) {
        const float c3 = 0.5f * (cur[k] - back[k]);
        const size_t a = k >= h ? k - h : 0, b = std::min(n - 1, k + h);
        float e = 0.f;
        for (size_t j = a; j <= b; j++) {
            const float d = 0.5f * (cur[j] - back[j]) - comb2d[j];
            e += d * d;
        }
        e /= (float)(b - a + 1);
        const float w = atvComb3DWeight(e, noiseVar, floorVar);
        out[k] = w * c3 + (1.f - w) * comb2d[k];
    }
}

} // namespace dect2
