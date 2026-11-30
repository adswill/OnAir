// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Analogue TV NTSC line comb: see dect2/atv/atv_comb.h.
#include "dect2/atv/atv_comb.h"
#include <algorithm>
#include <cmath>

namespace dect2 {

namespace {
constexpr double kPiC = 3.14159265358979323846;

// Windowed-sinc weights of the samples i0 - 7 .. i0 + 8 for a point frac (0 <= frac < 1) after i0, normalised to unit gain.
void fracTaps(double frac, float w[kCombTaps]) {
    double v[kCombTaps], sum = 0;
    for (int j = 0; j < kCombTaps; j++) {
        const double d = frac - (double)(j - 7);            // distance from the point to that sample
        const double sinc = std::fabs(d) < 1e-9 ? 1.0 : std::sin(kPiC * d) / (kPiC * d);
        const double win = std::fabs(d) >= 8.5 ? 0.0 : 0.5 * (1.0 + std::cos(kPiC * d / 8.5));
        v[j] = sinc * win;
        sum += v[j];
    }
    for (int j = 0; j < kCombTaps; j++) w[j] = (float)(v[j] / sum);
}
} // namespace

void combPrevLine(const float* ring, uint64_t mask, double pos0, size_t n, float* out) {
    const int64_t i0 = (int64_t)std::floor(pos0);
    float w[kCombTaps];
    fracTaps(pos0 - (double)i0, w);                          // the fraction is the same for every sample of the line
    for (size_t k = 0; k < n; k++) {
        float v = 0.f;
        for (int j = 0; j < kCombTaps; j++) v += w[j] * ring[(uint64_t)(i0 + (int64_t)k + j - 7) & mask];
        out[k] = v;
    }
}

void ntscCombChroma(const float* cur, const float* prev, const float* bp, float* out, size_t n, int half) {
    const size_t h = (size_t)std::max(0, half);
    // the disagreement of comb and band-pass, against the energy of both, over 2*half+1 samples: near 0 the comb is right, near 1 it is not
    for (size_t k = 0; k < n; k++) {
        const size_t a = k >= h ? k - h : 0, b = std::min(n - 1, k + h);
        float ed = 0.f, ec = 0.f, eb = 0.f;
        for (size_t j = a; j <= b; j++) {
            const float c = 0.5f * (cur[j] - prev[j]), p = bp[j], d = c - p;
            ed += d * d; ec += c * c; eb += p * p;
        }
        const float r = ed / (ec + eb + 1e-6f);
        const float s = std::min(1.f, std::max(0.f, (0.5f - r) / 0.25f));   // 1 = comb, 0 = band-pass, smooth in between
        out[k] = s * 0.5f * (cur[k] - prev[k]) + (1.f - s) * bp[k];
    }
}

} // namespace dect2
