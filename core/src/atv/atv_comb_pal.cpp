// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Analog TV, PAL: the luminance of one line with the two-line comb (dect2/atv/atv_comb_pal.h) in place of the chroma band-pass.
#include "dect2/atv/atv_comb_pal.h"
#include "dect2/dsp/dsp_compat.h"
#include <vector>

namespace dect2 {

// raw: the line; prev2: the same samples two lines back; bpf/nb: the chroma band-pass taps; bp: the band-pass of raw (already computed);
// lum[k] = raw[k] - chroma[k]. d, bpD, out are scratch buffers (resized here).
void atvPalCombLuma(const float* raw, const float* prev2, const float* bpf, int nb, const float* bp, size_t len, float thr2, float* lum,
                    std::vector<float>& d, std::vector<float>& bpD, std::vector<float>& out) {
    const size_t mb = (size_t)(nb / 2);
    d.resize(len); bpD.resize(len); out.resize(len);
    for (size_t k = 0; k < len; k++) d[k] = raw[k] - prev2[k];
    std::fill(bpD.begin(), bpD.end(), 0.f);
    if (len >= (size_t)nb) desamp(d.data(), 1, bpf, bpD.data() + mb, (int)(len - (size_t)nb + 1), nb);
    atvPalCombChroma(d.data(), bpD.data(), bp, len, thr2, out.data());
    for (size_t k = 0; k < len; k++) lum[k] = raw[k] - out[k];
}

}  // namespace dect2
