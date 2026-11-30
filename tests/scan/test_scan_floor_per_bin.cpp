// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The per-point floor of the sweep trace (dect2/scan/trace.h): one deep notch must not lift the rest of the range, and a signal reads its
// height above the local floor of its own point.
#include "dect2/scan/trace.h"
#include <cmath>
#include <cstdio>
#include <vector>

using namespace dect2::scan;

static int gFail = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); gFail++; } } while (0)

static void NotchAndSignalReadAboveTheirOwnFloor() {
    const size_t n = 2048;
    const double rate = 10e6;
    SpectrumTrace t(97e6, 103e6);
    std::vector<double> noise(n, 0.01);                       // -20 dB everywhere
    for (int h = 0; h < 30; h++) t.addHop(100e6, rate, 6e6, noise.data(), n, 0.1 * h);

    std::vector<double> p = noise;
    p[n / 2] = 1.0;                                           // signal at 0 dB, at DC of the hop
    p[n / 2 + 300] = 1e-6;                                    // one deep notch, -60 dB, about 1.5 MHz away
    t.addHop(100e6, rate, 6e6, p.data(), n, 3.0);

    const TraceSnapshot s = t.snapshot();
    size_t sig = 0, notch = 0;
    for (size_t j = 0; j < s.db.size(); j++) {
        if (std::isnan(s.db[j])) continue;
        if (s.db[j] > s.db[sig]) sig = j;
        if (s.db[j] < s.db[notch] || std::isnan(s.db[notch])) notch = j;
    }
    CHECK(sig != notch);
    // the signal sits about 20 dB above its own floor (the floor rises at most 0.05 dB per hop, so it is still near -20 dB)
    CHECK(std::fabs(s.aboveDb[sig] - 20.0) < 1.0);
    CHECK(std::fabs(s.topAboveDb - s.aboveDb[sig]) < 1e-9);
    // the notch reads at its own floor, and a plain noise point far from both reads at its floor too
    CHECK(std::fabs(s.aboveDb[notch]) < 1e-9);
    CHECK(std::fabs(s.aboveDb[0]) < 1e-9);
    // a global floor would have put the signal 60 dB up, so the per-point floor is what keeps it at about 20
    CHECK(s.aboveDb[sig] < 30.0);
}

int main() {
    NotchAndSignalReadAboveTheirOwnFloor();
    if (gFail) { printf("test_scan_floor_per_bin: %d failed\n", gFail); return 1; }
    printf("test_scan_floor_per_bin: all passed\n");
    return 0;
}
