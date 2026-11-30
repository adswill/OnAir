// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The early-late discriminator of the code loop with a fractional spacing (0.5 chip, the default, and 0.1 chip), on its own: the S-curve
// (early minus late correlation against the code phase error) has its zero at zero, slope 2 inside the spacing and 2 d beyond it, and a
// multipath echo a half chip later pulls the zero crossing, and the narrow spacing pulls it less.
#include "dect2/gnss/gnss_track.h"
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>
using namespace dect2;

static int failures = 0;
#define CHECK(c, ...) do { if (!(c)) { failures++; std::printf("FAIL line %d: ", __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

static const int kL = 1023;             // one code period of chips
static const double kRc = 0.25;         // four samples a chip
static const int kN = 4 * kL;           // one code period of samples

// (early - late) / N for a received code at phase e (chips), a direct path plus an echo a * echo chips later, against replicas at phase 0
// with a spacing of d chips either side of the prompt
static double discriminator(const std::vector<float>& chips, double e, double d, double a, double echo) {
    std::vector<float> x(kN), x2(kN), ep(kN), lp(kN);
    gnssFractionalReplica(chips.data(), kL, e, kRc, kN, 0, x.data());
    gnssFractionalReplica(chips.data(), kL, e + echo, kRc, kN, 0, x2.data());
    gnssFractionalReplica(chips.data(), kL, 0, kRc, kN, d, ep.data());
    gnssFractionalReplica(chips.data(), kL, 0, kRc, kN, -d, lp.data());
    double s = 0;
    for (int n = 0; n < kN; n++) s += ((double)x[n] + a * (double)x2[n]) * ((double)ep[n] - (double)lp[n]);
    return s / kN;
}

// the phase error where the discriminator crosses zero going up, searched over +-0.4 chip (0.005 steps, linear interpolation)
static double zeroCrossing(const std::vector<float>& chips, double d, double a, double echo) {
    const double step = 0.005;
    double pe = -0.4, pd = discriminator(chips, pe, d, a, echo);
    for (double e = -0.4 + step; e <= 0.4 + 1e-9; e += step) {
        const double dd = discriminator(chips, e, d, a, echo);
        if (pd < 0 && dd >= 0) return pe + step * (-pd) / (dd - pd);
        pe = e; pd = dd;
    }
    return NAN;
}

int main() {
    std::mt19937 rng(7);
    std::vector<float> chips(kL);
    for (auto& c : chips) c = (rng() & 1) ? 1.0f : -1.0f;

    double mp[2] = {0, 0};   // the multipath error (chips) for 0.5 and 0.1 chip
    const double spacings[2] = {0.5, 0.1};
    for (int i = 0; i < 2; i++) {
        const double d = spacings[i];
        const double z0 = discriminator(chips, 0, d, 0, 0);
        const double s = discriminator(chips, 0.02, d, 0, 0), sm = discriminator(chips, -0.02, d, 0, 0);
        const double far = discriminator(chips, 0.3, d, 0, 0);
        std::printf("d = %.2f chip: D(0) %+.4f  D(+0.02) %+.4f  D(-0.02) %+.4f  D(0.3) %+.4f (expect 2 min(d, 0.3) = %.2f)\n", d, z0, s, sm, far,
                    2 * std::fmin(d, 0.3));
        CHECK(std::fabs(z0) < 0.01, "d %.2f: S-curve zero at %.4f, expected 0", d, z0);
        CHECK(std::fabs(s - 0.04) < 0.01, "d %.2f: slope near zero: D(0.02) = %.4f, expected 0.04", d, s);
        CHECK(std::fabs(s + sm) < 0.01, "d %.2f: S-curve not odd: %.4f and %.4f", d, s, sm);
        CHECK(std::fabs(far - 2 * std::fmin(d, 0.3)) < 0.03, "d %.2f: D(0.3) = %.4f, expected %.2f", d, far, 2 * std::fmin(d, 0.3));

        // multipath: the echo at a = 0.5 of the direct amplitude, half a chip later. Expected zero shift: d = 0.1 gives -0.05 chip,
        // d = 0.5 gives -1/6 chip (solving 2 e + a 2 (e + 0.5) = 0 for the inner slope, and 2 e + a 2 d = 0 for the outer)
        const double zm = zeroCrossing(chips, d, 0.5, 0.5);
        mp[i] = std::fabs(zm);
        std::printf("d = %.2f chip: multipath zero crossing %+.4f chip\n", d, zm);
    }
    CHECK(std::fabs(mp[1] - 0.05) < 0.02, "d 0.10: multipath error %.4f chip, expected 0.05", mp[1]);
    CHECK(std::fabs(mp[0] - 1.0 / 6.0) < 0.03, "d 0.50: multipath error %.4f chip, expected 0.167", mp[0]);
    CHECK(mp[1] < mp[0], "narrow spacing has the larger multipath error: %.4f vs %.4f", mp[1], mp[0]);
    std::printf("%s: %d failure(s)\n", failures ? "FAILED" : "passed", failures);
    return failures ? 1 : 0;
}
