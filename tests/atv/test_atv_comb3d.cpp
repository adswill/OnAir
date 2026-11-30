// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The 3-D comb (dect2/atv/atv_comb3d.h) on synthetic lines: a still colour picture gets its chroma from the frame back, with less error than a
// 2-D comb that leaks luminance into chroma; a moving edge (the frame back differs in luminance) keeps the 2-D result exactly.
#include "dect2/atv/atv_comb3d.h"
#include <cmath>
#include <cstdio>
#include <vector>

using namespace dect2;

int main() {
    const size_t n = 400;
    const float floorVar = 0.05f * 0.05f;    // (0.05 of the span)^2, as the picture code uses on a clean signal
    std::vector<float> cur(n), back(n), c2(n), out(n), truth(n), move(n);
    for (size_t k = 0; k < n; k++) {
        const double y = 0.5 + 0.3 * std::sin(2 * M_PI * (double)k / 23.0);   // luminance with detail
        const double c = 0.2 * std::sin(2 * M_PI * 0.3 * (double)k);          // chrominance on the subcarrier
        truth[k] = (float)c;
        cur[k] = (float)(y + c);
        back[k] = (float)(y - c);                                              // still picture: the colour is inverted a frame later
        c2[k] = (float)(c + 0.02 * std::sin(2 * M_PI * (double)k / 23.0));    // the 2-D comb leaks a little luminance
        move[k] = (float)(y - c + 0.25);                                       // a moving edge: the frame back has a different luminance
    }
    // still: the 3-D estimate is used, so its error is far below the 2-D comb's
    atvComb3DChroma(cur.data(), back.data(), c2.data(), n, 0.f, floorVar, out.data());
    double e2 = 0, e3 = 0, em = 0;
    std::vector<float> moved(n);
    for (size_t k = 0; k < n; k++) {
        e2 += (c2[k] - truth[k]) * (c2[k] - truth[k]);
        e3 += (out[k] - truth[k]) * (out[k] - truth[k]);
    }
    std::printf("still: 2-D chroma error %.6f, 3-D %.6f\n", e2 / n, e3 / n);
    int fails = 0;
    if (!(e3 < 0.25 * e2)) { std::printf("FAIL: the 3-D comb did not beat the 2-D comb on a still picture\n"); fails++; }
    // moving edge: the 3-D estimate disagrees by far more than noise, so the 2-D result is kept
    atvComb3DChroma(cur.data(), move.data(), c2.data(), n, 0.f, floorVar, moved.data());
    for (size_t k = 0; k < n; k++) em = std::max(em, (double)std::fabs(moved[k] - c2[k]));
    std::printf("moving edge: largest change from the 2-D comb %.6f\n", em);
    if (!(em < 1e-6)) { std::printf("FAIL: a moving edge was not left to the 2-D comb\n"); fails++; }
    // the weight: 1 at a clean still, 0 for a clear disagreement
    const float w1 = atvComb3DWeight(0.f, 0.f, floorVar), w0 = atvComb3DWeight(0.0625f, 0.f, floorVar);
    std::printf("weight still %.2f, moving %.2f\n", w1, w0);
    if (!(w1 == 1.f && w0 == 0.f)) { std::printf("FAIL: weight limits\n"); fails++; }
    return fails ? 1 : 0;
}
