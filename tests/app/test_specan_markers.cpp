// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Spectrum analyser markers (app/specan/specan_markers.h): the snap to the highest bin within +-5 bins, the edges of the trace, NaN bins
// and the difference between two markers.
#include "../../app/specan/specan_markers.h"
#include <cmath>
#include <cstdio>
#include <vector>

static int failures = 0;

#define CHECK(c, msg) do { if (!(c)) { failures++; std::printf("FAIL: %s (line %d)\n", msg, __LINE__); } } while (0)

using namespace specan_markers;

// a trace of 100 bins from 100 MHz, 1 kHz apart, flat at -90 dB apart from the bins given
static std::vector<float> trace(std::vector<std::pair<int, float>> peaks = {}) {
    std::vector<float> v(100, -90.f);
    for (auto& p : peaks) v[(size_t)p.first] = p.second;
    return v;
}

int main() {
    const double lo = 100e6, bin = 1e3;

    // snap: a click on a bin with a peak 3 bins away moves to the peak
    {
        auto v = trace({{20, -40.f}});
        Point p;
        CHECK(snapToPeak(v, lo, bin, lo + 17 * bin, kSnapBins, p), "a click inside the trace snaps");
        CHECK(std::fabs(p.hz - (lo + 20 * bin)) < 1e-6, "the click 3 bins below the peak snaps up to it");
        CHECK(std::fabs(p.db + 40.f) < 1e-6f, "the snapped level is the peak's");
    }
    // snap: a peak 6 bins away is out of reach, the click keeps its own bin
    {
        auto v = trace({{26, -40.f}});
        Point p;
        CHECK(snapToPeak(v, lo, bin, lo + 20 * bin, kSnapBins, p), "a click at 20 snaps");
        CHECK(std::fabs(p.hz - (lo + 20 * bin)) < 1e-6, "a peak 6 bins away is not reached");
        CHECK(std::fabs(p.db + 90.f) < 1e-6f, "the level is the clicked bin's");
    }
    // snap: exactly 5 bins away is reached
    {
        auto v = trace({{25, -40.f}});
        Point p;
        CHECK(snapToPeak(v, lo, bin, lo + 20 * bin, kSnapBins, p), "a click at 20 snaps (5 bins)");
        CHECK(std::fabs(p.hz - (lo + 25 * bin)) < 1e-6, "a peak exactly 5 bins away is reached");
    }
    // snap: the highest of several bins in reach wins, not the nearest
    {
        auto v = trace({{18, -60.f}, {22, -50.f}, {24, -55.f}});
        Point p;
        CHECK(snapToPeak(v, lo, bin, lo + 20 * bin, kSnapBins, p), "several peaks in reach");
        CHECK(std::fabs(p.hz - (lo + 22 * bin)) < 1e-6, "the highest bin within reach wins");
    }
    // snap: a tie keeps the nearer bin
    {
        auto v = trace({{18, -50.f}, {21, -50.f}});
        Point p;
        CHECK(snapToPeak(v, lo, bin, lo + 20 * bin, kSnapBins, p), "tie case");
        CHECK(std::fabs(p.hz - (lo + 21 * bin)) < 1e-6, "on a tie the nearer bin wins");
    }
    // snap: NaN bins are skipped
    {
        auto v = trace({{21, -50.f}});
        v[20] = std::nanf("");
        Point p;
        CHECK(snapToPeak(v, lo, bin, lo + 20 * bin, kSnapBins, p), "NaN at the click");
        CHECK(std::fabs(p.hz - (lo + 21 * bin)) < 1e-6, "a NaN bin is not chosen");
        CHECK(std::isfinite(p.db), "the level is finite");
    }
    // snap: outside the trace the click is refused
    {
        auto v = trace();
        Point p;
        CHECK(!snapToPeak(v, lo, bin, lo - 2 * bin, kSnapBins, p), "below the trace is refused");
        CHECK(!snapToPeak(v, lo, bin, lo + 100 * bin, kSnapBins, p), "above the trace is refused");
        CHECK(!snapToPeak(std::vector<float>(), lo, bin, lo, kSnapBins, p), "an empty trace is refused");
        CHECK(!snapToPeak(v, lo, 0, lo, kSnapBins, p), "a zero bin width is refused");
    }
    // snap: the edges are inside the trace
    {
        auto v = trace({{0, -30.f}});
        Point p;
        CHECK(snapToPeak(v, lo, bin, lo, kSnapBins, p), "the first bin");
        CHECK(std::fabs(p.hz - lo) < 1e-6 && std::fabs(p.db + 30.f) < 1e-6f, "the first bin's peak is found at the edge");
        CHECK(snapToPeak(v, lo, bin, lo + 99 * bin, kSnapBins, p), "the last bin");
    }
    // delta: B minus A, in Hz and dB
    {
        Point a{100.0e6, -40.f}, b{100.5e6, -55.5f};
        const Delta d = delta(a, b);
        CHECK(std::fabs(d.dHz - 0.5e6) < 1e-3, "delta frequency is B - A");
        CHECK(std::fabs(d.dDb + 15.5f) < 1e-4f, "delta level is B - A");
        const Delta back = delta(b, a);
        CHECK(std::fabs(back.dHz + 0.5e6) < 1e-3 && std::fabs(back.dDb - 15.5f) < 1e-4f, "swapping the markers flips the sign");
    }

    if (failures) { std::printf("%d failure(s)\n", failures); return 1; }
    std::printf("specan markers: all checks passed\n");
    return 0;
}
