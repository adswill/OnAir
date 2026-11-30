// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The ppm arithmetic of "Use as ppm correction" in the carrier frequency accuracy meter: the sign against a simulated clock (the carrier of a radio whose clock
// runs fast reads low), the rounding, the clamp to the setting's range, and when a reading counts as settled. Simulated numbers only.
#include "dect2/x40/freqacc_ppm.h"
#include <cmath>
#include <cstdio>
using namespace dect2::ppmapply;
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

int main() {
    // 1. sign: a clock 3 ppm fast with the setting at 0 shows the carrier 3 ppm low, so the setting goes to +3; a clock 2 ppm slow reads high and goes to -2
    { double out = 99; const double F = 10e6;
      CHECK(correctionPpm(0, -3e-6 * F, F, out) && std::fabs(out - 3.0) < 1e-9, "fast clock: %.4f want 3", out);
      CHECK(correctionPpm(0, 2e-6 * F, F, out) && std::fabs(out + 2.0) < 1e-9, "slow clock: %.4f want -2", out); }
    // 2. the simulated radio: a clock error pt with the setting p0 in use shows the carrier at F - F*(1+pt)/(1+p0); writing the result gives the clock error pt
    for (double F : {1e6, 100e6, 1090e6}) for (double pt : {-30.0, -1.2, 0.0, 4.4, 20.0}) for (double p0 : {0.0, 3.0, -7.5}) {
        const double fb = F * (1.0 - (1.0 + pt * 1e-6) / (1.0 + p0 * 1e-6));
        double out = 0;
        CHECK(correctionPpm(p0, fb, F, out), "F %.0f: no result", F);
        CHECK(std::fabs(out - pt) < 0.006, "F %.0f pt %.2f p0 %.2f: wrote %.4f", F, pt, p0, out);
    }
    // 3. rounding to 0.01 ppm, and the clamp to the setting's range
    { double out = 0;
      CHECK(correctionPpm(0, 1.23456e-6 * 10e6, 10e6, out) && out == -1.23, "rounding: %.6f want -1.23", out);
      CHECK(correctionPpm(190, -15e-6 * 10e6, 10e6, out) && out == kMaxPpm, "clamp high: %.3f", out);
      CHECK(correctionPpm(-190, 15e-6 * 10e6, 10e6, out) && out == kMinPpm, "clamp low: %.3f", out); }
    // 4. no tuned frequency, or a non-finite reading, gives no value
    { double out = 0;
      CHECK(!correctionPpm(0, 5, 0, out), "zero centre accepted");
      CHECK(!correctionPpm(0, std::nan(""), 10e6, out), "NaN offset accepted");
      CHECK(!correctionPpm(std::nan(""), 5, 10e6, out), "NaN setting accepted"); }
    // 5. settled: the carrier present, ten readings, scatter within 0.2 ppm of the tuned frequency
    CHECK(settled(true, 10, 1.0, 10e6), "a 0.1 ppm scatter with ten readings is not settled");
    CHECK(!settled(true, 9, 1.0, 10e6), "nine readings accepted");
    CHECK(!settled(false, 50, 1.0, 10e6), "no carrier accepted");
    CHECK(!settled(true, 50, 3.0, 10e6), "a 0.3 ppm scatter accepted");
    CHECK(!settled(true, 50, 1.0, 0), "zero centre accepted");
    printf(fails ? "ppmapply: %d FAILED\n" : "ppmapply: ok\n", fails);
    return fails ? 1 : 0;
}
