// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The sweep trace (dect2/scan/trace.h): empty, one hop placed at its bins, latest power wins, stitched hops cover a range, the sweep head,
// the trailing hop rate and its restart on a new pass, bad input ignored, the vertical scale.
#include "dect2/scan/trace.h"
#include <cmath>
#include <cstdio>
#include <vector>

using namespace dect2::scan;

static int gFail = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); gFail++; } } while (0)
#define NEAR(a, b, tol) CHECK(std::fabs((a) - (b)) <= (tol))

static void EmptyTrace() {
    SpectrumTrace t(118e6, 137e6);
    const TraceSnapshot s = t.snapshot();
    CHECK(s.db.size() == SpectrumTrace::kPoints);
    for (double v : s.db) if (!std::isnan(v)) { CHECK(false); break; }
    CHECK(s.hopsPerSec == 0);
    CHECK(s.headHz == 0);
    NEAR(s.pointHz(0), 118e6 + 0.5 * (137e6 - 118e6) / 2000.0, 1e-3);
}

static void OneHopPlacesItsBins() {
    // 10 MHz wide hop at 100 MHz, 2048 bins: a peak 100 bins above DC, the rest at 0.01
    const size_t n = 2048;
    const double rate = 10e6, binHz = rate / n;
    std::vector<double> p(n, 0.01);
    p[n / 2 + 100] = 1.0;
    SpectrumTrace t(97e6, 103e6);
    t.addHop(100e6, rate, 4e6, p.data(), n, 0.0);
    const TraceSnapshot s = t.snapshot();
    const double peakF = 100e6 + 100 * binHz;
    size_t jp = 0;
    for (size_t j = 0; j < s.db.size(); j++) if (std::fabs(s.pointHz(j) - peakF) < std::fabs(s.pointHz(jp) - peakF)) jp = j;
    NEAR(s.db[jp], 0.0, 1e-9);
    // a point well inside the usable part, away from the peak, sits at the floor (-20 dB)
    size_t jf = 0;
    for (size_t j = 0; j < s.db.size(); j++) if (std::fabs(s.pointHz(j) - 101e6) < std::fabs(s.pointHz(jf) - 101e6)) jf = j;
    NEAR(s.db[jf], -20.0, 1e-6);
    // outside the usable 4 MHz (+-2 MHz) nothing is drawn
    for (size_t j = 0; j < s.db.size(); j++) {
        const bool inside = std::fabs(s.pointHz(j) - 100e6) <= 2e6;
        CHECK(inside == !std::isnan(s.db[j]));
    }
    NEAR(s.headHz, 100e6, 1e-6);
    NEAR(s.topDb, 0.0, 1e-9);
    NEAR(s.floorDb, -20.0, 1e-6);
}

static void LatestHopWins() {
    const size_t n = 64;
    std::vector<double> a(n, 1.0), b(n, 0.1);
    SpectrumTrace t(97e6, 103e6);
    t.addHop(100e6, 10e6, 4e6, a.data(), n, 0.0);
    t.addHop(100e6, 10e6, 4e6, b.data(), n, 1.0);
    const TraceSnapshot s = t.snapshot();
    for (double v : s.db) if (!std::isnan(v)) { NEAR(v, -10.0, 1e-9); }
}

static void StitchCoversTheRange() {
    // hops 4 MHz apart with 4 MHz usable: together they cover 118 to 138 MHz, so every point of 118 to 137 is drawn
    const size_t n = 256;
    std::vector<double> p(n, 1.0);
    SpectrumTrace t(118e6, 137e6);
    for (int k = 0; k < 5; k++) t.addHop(120e6 + k * 4e6, 10e6, 4e6, p.data(), n, k * 0.1);
    const TraceSnapshot s = t.snapshot();
    for (double v : s.db) CHECK(!std::isnan(v));
    NEAR(s.headHz, 136e6, 1e-6);
}

static void HopRateOverTheWindow() {
    const size_t n = 64;
    std::vector<double> p(n, 1.0);
    SpectrumTrace t(118e6, 137e6, 100, 5.0);
    for (int k = 0; k <= 10; k++) t.addHop(120e6, 10e6, 4e6, p.data(), n, k / 10.0);
    NEAR(t.hopsPerSec(), 10.0, 1e-6);            // 11 hops in 1 s: 10 gaps per second
    SpectrumTrace w(118e6, 137e6, 100, 5.0);
    for (int k = 0; k <= 10; k++) w.addHop(120e6, 10e6, 4e6, p.data(), n, (double)k);
    NEAR(w.hopsPerSec(), 1.0, 1e-6);             // hops 5 s..10 s stay in the window: 6 hops, 5 gaps
}

static void ClockRestartsOnANewPass() {
    const size_t n = 64;
    std::vector<double> p(n, 1.0);
    SpectrumTrace t(118e6, 137e6, 100, 5.0);
    t.addHop(120e6, 10e6, 4e6, p.data(), n, 0.0);
    t.addHop(120e6, 10e6, 4e6, p.data(), n, 1.0);
    t.addHop(120e6, 10e6, 4e6, p.data(), n, 2.0);
    t.addHop(120e6, 10e6, 4e6, p.data(), n, 0.5);   // clock went back: a new pass
    NEAR(t.hopsPerSec(), 0.0, 1e-9);
    t.addHop(120e6, 10e6, 4e6, p.data(), n, 1.0);
    NEAR(t.hopsPerSec(), 2.0, 1e-6);                // 0.5 s and 1.0 s: one gap in 0.5 s
}

static void BadInputIsIgnored() {
    const size_t n = 64;
    std::vector<double> p(n, 1.0);
    SpectrumTrace t(118e6, 137e6, 100);
    t.addHop(120e6, 10e6, 4e6, nullptr, n, 0.0);
    t.addHop(120e6, 10e6, 4e6, p.data(), 1, 0.0);
    t.addHop(120e6, 0, 4e6, p.data(), n, 0.0);
    t.addHop(120e6, 10e6, 0, p.data(), n, 0.0);
    const TraceSnapshot s = t.snapshot();
    CHECK(s.headHz == 0);
    for (double v : s.db) if (!std::isnan(v)) { CHECK(false); break; }
}

int main() {
    EmptyTrace();
    OneHopPlacesItsBins();
    LatestHopWins();
    StitchCoversTheRange();
    HopRateOverTheWindow();
    ClockRestartsOnANewPass();
    BadInputIsIgnored();
    if (gFail) { printf("test_scan_trace: %d failed\n", gFail); return 1; }
    printf("test_scan_trace: all passed\n");
    return 0;
}
