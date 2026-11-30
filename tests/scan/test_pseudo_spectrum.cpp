// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The Hunt pseudo-spectrum scale (dect2/scan/pseudo_spectrum.h): floor is zero, clipping at both ends, NaN kept, one shared threshold,
// and the level read at a frequency of a sweep.
#include "dect2/scan/pseudo_spectrum.h"
#include <cmath>
#include <cstdio>

using namespace dect2::scan;

static int gFail = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); gFail++; } } while (0)
#define NEAR(a, b, tol) CHECK(std::fabs((a) - (b)) <= (tol))

static void FloorIsZeroAndAboveIsScaled() {
    PseudoScale s;                                   // 30 dB view, 10 dB threshold
    NEAR(pseudoAboveFloor(-80, -80), 0, 1e-9);       // the floor itself is 0 dB
    NEAR(pseudoAboveFloor(-65, -80), 15, 1e-9);
    NEAR(pseudoFraction(-65, -80, s), 0.5, 1e-9);
    NEAR(pseudoFraction(-80, -80, s), 0, 1e-9);
}

static void ClipsAtBothEnds() {
    PseudoScale s;
    NEAR(pseudoFraction(-120, -80, s), 0, 1e-9);     // below the floor: clipped to the bottom
    NEAR(pseudoFraction(-20, -80, s), 1, 1e-9);      // 60 dB above: clipped to the top
}

static void NanStaysNan() {
    CHECK(std::isnan(pseudoAboveFloor(std::nan(""), -80)));
    CHECK(std::isnan(pseudoFraction(std::nan(""), -80)));
}

static void SharedThreshold() {
    PseudoScale s;
    NEAR(pseudoThresholdFraction(s), 10.0 / 30.0, 1e-9);
    // a point exactly on the threshold sits on the line
    NEAR(pseudoFraction(-70, -80, s), pseudoThresholdFraction(s), 1e-9);
    PseudoScale bad; bad.scaleDb = 0;
    NEAR(pseudoThresholdFraction(bad), 0, 1e-9);
    CHECK(std::isnan(pseudoFraction(-70, -80, bad)));
}

static void LevelAtFrequency() {
    TraceSnapshot sn;
    sn.loHz = 100e6; sn.hiHz = 110e6; sn.floorDb = -80;
    sn.db.assign(10, -80.0);
    sn.db[5] = -65;                                   // the bin that holds 105.5 MHz
    NEAR(pseudoLevelAt(sn, 105.5e6), 15, 1e-9);
    NEAR(pseudoLevelAt(sn, 100e6), 0, 1e-9);          // the low edge is in bin 0
    NEAR(pseudoLevelAt(sn, 110e6), 0, 1e-9);          // the high edge is clamped to the last bin
    CHECK(std::isnan(pseudoLevelAt(sn, 99e6)));       // outside the range
    CHECK(std::isnan(pseudoLevelAt(sn, 111e6)));
    sn.db[6] = std::nan("");                          // not swept yet
    CHECK(std::isnan(pseudoLevelAt(sn, 106e6)));
    TraceSnapshot empty;
    CHECK(std::isnan(pseudoLevelAt(empty, 1e6)));
}

int main() {
    FloorIsZeroAndAboveIsScaled();
    ClipsAtBothEnds();
    NanStaysNan();
    SharedThreshold();
    LevelAtFrequency();
    if (gFail == 0) printf("test_pseudo_spectrum: all checks passed\n");
    return gFail ? 1 : 0;
}
