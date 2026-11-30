// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// HackRF firmware sweep step table, linear mode: 20 MHz steps, contiguous captures, the same table for any scan profile rate.
#include "dect2/fastscan/fwsweep.h"
#include "dect2/fastscan/plan.h"
#include <cmath>
#include <cstdio>

using namespace dect2::fastscan;
static int gFail = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); gFail++; } } while (0)

static void LinearStepTable() {
    FastPlanConfig w; w.bands = {{100e6, 1100e6}};   // 1 GHz
    const FwSweepPlan lin = planFirmwareSweep(w, radioProfile("hackrf"));
    CHECK(!lin.interleaved && std::fabs(lin.stepHz - 20e6) < 1 && std::fabs(lin.offsetHz - 10e6) < 1);
    CHECK(kFirmwareRateHz == 20e6);
    // the step does not depend on the scan profile's rate: the firmware always runs at 20 Msps
    RadioProfile slow = radioProfile("hackrf"); slow.rateHz = 2.4e6;
    CHECK(std::fabs(planFirmwareSweep(w, slow).stepHz - 20e6) < 1);
    // 50 hops cover 1 GHz; the table walks the captures from the low edge with no gap and no step beyond the range
    const double lo = lin.loMhz * 1e6, step = lin.stepHz;
    const int n = (int)std::lround((lin.hiMhz * 1e6 - lo) / step);
    CHECK(n == 50);
    double edge = lo;   // top of the coverage so far
    for (int k = 0; k < n; k++) {
        const double header = lo + k * step;            // libhackrf: the low edge of the tuning
        const double centre = header + lin.offsetHz;    // the radio is centred offsetHz above it
        const double winLo = centre - kFirmwareRateHz / 2, winHi = centre + kFirmwareRateHz / 2;
        CHECK(std::fabs(winLo - edge) < 1);              // contiguous with the previous capture
        edge = winHi;
    }
    CHECK(std::fabs(edge - (lo + n * step)) < 1);
    // the interleaved table keeps its 20 MHz step and 7.5 MHz offset
    const FwSweepPlan il = planFirmwareSweep(w, radioProfile("hackrf"), true);
    CHECK(il.interleaved && std::fabs(il.stepHz - 20e6) < 1 && std::fabs(il.offsetHz - 7.5e6) < 1);
}

int main() {
    LinearStepTable();
    if (gFail == 0) printf("fwsweep_steps: all passed\n");
    return gFail ? 1 : 0;
}
