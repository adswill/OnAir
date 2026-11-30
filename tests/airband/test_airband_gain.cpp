// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The airband automatic gain profile (airband_gain.h): peak-hold headroom, room for strong ground stations, slow release. Only the airband
// mode (stdMode 28) gets it; the other modes keep their own targets.
#include "dect2/airband/airband_gain.h"
#include "dect2/source/autogain.h"
using namespace dect2;
#include "../common/test_util.h"

int main() {
    const ag::ModeTarget air = ag::modeTargetFor(28, 25e3, 2.4e6, 124e6);
    CHECK(air.usePeakHold, "airband judges the headroom from the peak hold");
    CHECK(air.headroomDb >= 12.0, "headroom for strong ground stations: %.1f dB", air.headroomDb);
    CHECK(air.minHeadroomDb >= 8.0, "minimum headroom: %.1f dB", air.minHeadroomDb);
    CHECK(air.maxStepDb <= 2.0, "slow release: upward step %.1f dB", air.maxStepDb);
    CHECK(air.clipLimit == ag::ModeTarget().clipLimit, "the overload limit is unchanged");

    // the profile only tightens: a target that already has more headroom keeps it
    ag::ModeTarget roomy;
    roomy.headroomDb = 20; roomy.minHeadroomDb = 15; roomy.maxStepDb = 1;
    airband::applyAirbandGainProfile(roomy);
    CHECK(roomy.headroomDb == 20 && roomy.minHeadroomDb == 15 && roomy.maxStepDb == 1, "an existing stricter target is kept");

    // other modes are not touched: DAB (stdMode 4) has no peak hold and keeps its own headroom
    const ag::ModeTarget dab = ag::modeTargetFor(4, 1.5e6, 2.4e6, 220e6);
    CHECK(!dab.usePeakHold, "DAB keeps the average-based headroom");
    CHECK(dab.headroomDb == 7, "DAB headroom unchanged: %.1f dB", dab.headroomDb);

    return testSummary("airband_gain");
}
