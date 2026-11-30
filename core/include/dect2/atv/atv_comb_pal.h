// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Analog TV, PAL: the chrominance of one line from the two-line comb. The subcarrier turns 90 degrees per line and the V sign flips every
// line, so the line two back carries the chrominance inverted. D = L(n) - L(n-2) is then the chrominance alone where the picture is still
// (chroma estimate D / 2). Where the two lines disagree (a moving or diagonal edge) D has energy outside the chroma band; there the comb's
// share falls to 0 and the band-pass estimate is used. tests/atv/test_atv_palcomb.cpp checks both cases.
#pragma once
#include <algorithm>
#include <cstddef>
#include <vector>

namespace dect2 {

// Off by default: the two-line comb reached 20.3 dB PSNR at 40 dB C/N (the bench needs 22) after the agreement threshold was tightened.
// The band-pass chroma decode is used instead; set to true to try the comb.
inline constexpr bool kAtvPalCombOn = false;

// d: L(n) - L(n-2); bpD: the chroma band-pass of d; bpC: the chroma band-pass of the line; thr2: the out-of-band power the comb tolerates
// (noise level squared terms). out[k] is the chroma estimate, and the luminance of the line is line[k] - out[k].
inline void atvPalCombChroma(const float* d, const float* bpD, const float* bpC, size_t n, float thr2, float* out) {
    const float thr = std::max(thr2, 1e-30f);
    for (size_t k = 0; k < n; k++) {
        const float e = d[k] - bpD[k];                        // the part of d outside the chroma band: the lines disagree
        const float w = thr / (thr + e * e);                  // 1 where the lines agree, 0 at a clear disagreement
        out[k] = w * 0.5f * d[k] + (1.f - w) * bpC[k];
    }
}

// The luminance of one PAL line: lum[k] = raw[k] - chroma[k], chroma from atvPalCombChroma with d = raw - prev2 (prev2: the same samples two
// lines back). bp is the chroma band-pass of raw, bpf/nb its taps. d, bpD and out are scratch (src/atv/atv_comb_pal.cpp).
void atvPalCombLuma(const float* raw, const float* prev2, const float* bpf, int nb, const float* bp, size_t len, float thr2, float* lum,
                    std::vector<float>& d, std::vector<float>& bpD, std::vector<float>& out);

}  // namespace dect2
