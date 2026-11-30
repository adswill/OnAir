// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Analog TV, PAL: the two-line comb (dect2/atv/atv_comb_pal.h) against the chroma band-pass on synthetic PAL lines. On a still edge the comb
// must keep chroma out of the luminance (far better than the band-pass); on a diagonal edge, where the two lines disagree, it must not be
// clearly worse than the band-pass.
#include "dect2/atv/atv_comb_pal.h"
#include "dect2/dsp/dsp_compat.h"
#include <cmath>
#include <cstdio>
#include <vector>

using namespace dect2;

namespace {

const double kPi = 3.14159265358979323846;
const size_t kLen = 2048;
const int kNb = 63, kM = kNb / 2;

// luminance of line n: a step edge that moves edgeStep samples per line (0 = still picture)
double lumaOf(int n, size_t x, double edgeStep) {
    const double edge = 600.0 + edgeStep * n;
    return (double)x < edge ? 0.2 : 0.6;
}

// line n: that luminance plus a chroma carrier at a quarter of the sample rate, its phase turning 90 degrees per line (so line n-2 carries
// the chroma inverted, as PAL does)
std::vector<float> line(int n, double edgeStep) {
    std::vector<float> v(kLen);
    for (size_t x = 0; x < kLen; x++) {
        const double c = 0.25 * std::cos(2 * kPi * 0.25 * (double)x + n * kPi / 2);
        v[x] = (float)(lumaOf(n, x, edgeStep) + c);
    }
    return v;
}

// chroma band-pass, 0.2 to 0.3 of the sample rate, windowed sinc, symmetric about kM
std::vector<float> taps() {
    std::vector<float> h(kNb);
    auto lp = [](double fc, int j) {
        const double t = j - kM;
        const double s = t == 0 ? 2 * fc : std::sin(2 * kPi * fc * t) / (kPi * t);
        return s * (0.54 - 0.46 * std::cos(2 * kPi * j / (kNb - 1)));
    };
    for (int j = 0; j < kNb; j++) h[(size_t)j] = (float)(lp(0.3, j) - lp(0.2, j));
    return h;
}

// rms error of the luminance of line 10 against the true luminance, over the part of the line the band-pass covers fully
double run(double edgeStep, bool comb, const std::vector<float>& h) {
    const int n = 10;
    const std::vector<float> raw = line(n, edgeStep), prev2 = line(n - 2, edgeStep);
    std::vector<float> bp(kLen, 0.f), lum(kLen), d, bpD, out;
    desamp(raw.data(), 1, h.data(), bp.data() + kM, (int)(kLen - (size_t)kNb + 1), kNb);
    if (comb) atvPalCombLuma(raw.data(), prev2.data(), h.data(), kNb, bp.data(), kLen, 0.05f * 0.05f, lum.data(), d, bpD, out);
    else for (size_t k = 0; k < kLen; k++) lum[k] = raw[k] - bp[k];
    double s = 0;
    int c = 0;
    for (size_t x = (size_t)kNb; x + (size_t)kNb < kLen; x++) {
        const double e = lum[x] - lumaOf(n, x, edgeStep);
        s += e * e;
        c++;
    }
    return std::sqrt(s / c);
}

}  // namespace

int main() {
    const std::vector<float> h = taps();
    const double bpStill = run(0.0, false, h), cbStill = run(0.0, true, h);
    const double bpDiag = run(3.0, false, h), cbDiag = run(3.0, true, h);
    std::printf("still edge: band-pass %.5f comb %.5f; diagonal edge: band-pass %.5f comb %.5f\n", bpStill, cbStill, bpDiag, cbDiag);
    int bad = 0;
    if (!(bpStill > 1e-4)) { bad++; std::printf("FAIL: the band-pass shows no error on the still edge (test not sensitive)\n"); }
    if (!(cbStill * 4 < bpStill)) { bad++; std::printf("FAIL: comb not clearly better than band-pass on the still edge\n"); }
    if (!(cbStill < 2e-3)) { bad++; std::printf("FAIL: chroma left in luminance on the still edge\n"); }
    if (!(cbDiag <= 1.5 * bpDiag)) { bad++; std::printf("FAIL: comb clearly worse than band-pass on the diagonal edge\n"); }
    if (bad) return 1;
    std::printf("PASS\n");
    return 0;
}
