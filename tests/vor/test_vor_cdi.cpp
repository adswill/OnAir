// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// VOR course deviation (vor_cdi.h): wraps at 0 / 360, TO / FROM at the 90 degree boundaries, needle clamping at full scale.
#include "dect2/vor/vor_cdi.h"
#include <cmath>
#include "../common/test_util.h"
using namespace dect2;

static bool near(double a, double b) { return std::fabs(a - b) < 1e-9; }

int main() {
    // deviation wraps across north: radial 359 against OBS 1 is -2, radial 1 against OBS 359 is +2
    VorCdi c = vorCdi(359, 1);
    CHECK(near(c.deviationDeg, -2), "359 vs 1: dev %.3f", c.deviationDeg);
    c = vorCdi(1, 359);
    CHECK(near(c.deviationDeg, 2), "1 vs 359: dev %.3f", c.deviationDeg);

    // OBS 360 is OBS 0; a negative OBS wraps too
    c = vorCdi(5, 360);
    CHECK(near(c.deviationDeg, 5), "5 vs 360: dev %.3f", c.deviationDeg);
    c = vorCdi(5, -350);   // OBS -350 is OBS 10
    CHECK(near(c.deviationDeg, -5), "5 vs -350: dev %.3f", c.deviationDeg);

    // the 180 point: the range is -180 .. 180, so a reciprocal course gives +180 both ways
    c = vorCdi(180, 0);
    CHECK(near(c.deviationDeg, 180), "180 vs 0: dev %.3f", c.deviationDeg);
    c = vorCdi(0, 180);
    CHECK(near(c.deviationDeg, 180), "0 vs 180: dev %.3f", c.deviationDeg);

    // TO / FROM at the 90 degree boundaries
    CHECK(!vorCdi(0, 0).to, "radial 0 on OBS 0 is FROM");
    CHECK(!vorCdi(89.9, 0).to, "89.9 is FROM");
    CHECK(vorCdi(90, 0).to, "90 is TO (boundary counts as the reciprocal side)");
    CHECK(vorCdi(180, 0).to, "180 on OBS 0 is TO");
    CHECK(vorCdi(270, 0).to, "270 (-90) is TO");
    CHECK(!vorCdi(270.1, 0).to, "270.1 (-89.9) is FROM");
    CHECK(!vorCdi(359.9, 0).to, "359.9 is FROM");
    CHECK(vorCdi(0, 180).to, "radial 0 on OBS 180 is TO");
    CHECK(!vorCdi(180, 180).to, "radial 180 on OBS 180 is FROM");

    // needle: full scale at +-10 deg, clamped beyond
    c = vorCdi(5, 0);
    CHECK(near(c.needle, 0.5), "5 deg is half scale: %.3f", c.needle);
    c = vorCdi(10, 0);
    CHECK(near(c.needle, 1), "10 deg is full scale: %.3f", c.needle);
    c = vorCdi(37, 0);
    CHECK(near(c.needle, 1), "37 deg clamps to +1: %.3f", c.needle);
    c = vorCdi(355, 0);   // 5 deg left of OBS 0 across north
    CHECK(near(c.needle, -0.5), "355 vs 0 is half scale left: %.3f", c.needle);
    c = vorCdi(200, 0);
    CHECK(near(c.needle, -1), "-160 clamps to -1: %.3f", c.needle);

    printf(fails ? "vor cdi: %d FAILED\n" : "vor cdi: all passed\n", fails);
    return fails ? 1 : 0;
}
