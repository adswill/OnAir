// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// DGPS band scan: the channel plan (283.5 to 325 kHz, 0.5 kHz steps), the wrap at the top, the dwell timing and the one-row-per-station list.
#include "dect2/dgps/dgps_scan.h"
#include <cmath>
#include <cstdio>
using namespace dect2::dgps::scan;
static int fails = 0;
#define CHECK(c, fmt, ...) do { if (!(c)) { printf("FAIL line %d: " fmt "\n", __LINE__ __VA_OPT__(,) __VA_ARGS__); fails++; } } while (0)   // Flawfinder: ignore (the format is a literal)

int main() {
    const Plan p;
    const int n = stepCount(p);
    CHECK(n == 84, "channel count %d, want 84 (283.5..325 in 0.5 kHz, both ends)", n);
    CHECK(std::fabs(channelKhz(p, 0) - 283.5) < 1e-9, "first channel %.3f", channelKhz(p, 0));
    CHECK(std::fabs(channelKhz(p, n - 1) - 325.0) < 1e-9, "last channel %.3f", channelKhz(p, n - 1));
    CHECK(std::fabs(channelKhz(p, 1) - 284.0) < 1e-9, "second channel %.3f", channelKhz(p, 1));
    CHECK(nextStep(0, n) == 1, "next of 0");
    CHECK(nextStep(n - 1, n) == 0, "wrap at the top");
    CHECK(nextStep(0, 0) == 0, "empty plan stays at 0");

    Plan bad; bad.stepKhz = 0;
    CHECK(stepCount(bad) == 0, "zero step must give no channels");
    Plan back; back.loKhz = 330; back.hiKhz = 325;
    CHECK(stepCount(back) == 0, "hi below lo must give no channels");
    Plan one; one.loKhz = 300; one.hiKhz = 300;
    CHECK(stepCount(one) == 1, "a single channel band");

    CHECK(!dwellDone(10.0, 15.9, p.dwellSec), "dwell not over at 5.9 s");
    CHECK(dwellDone(10.0, 16.0, p.dwellSec), "dwell over at 6 s");

    CHECK(std::fabs(beaconKhz(300.0, 120.0) - 300.12) < 1e-9, "offset of +120 Hz adds 0.12 kHz");
    CHECK(std::fabs(beaconKhz(300.0, -500.0) - 299.5) < 1e-9, "offset of -500 Hz subtracts 0.5 kHz");

    std::vector<Heard> list;
    noteHeard(list, 7, 300.0, -30.f, 200, 1000);
    CHECK(list.size() == 1 && list[0].hits == 1, "first hearing makes one row");
    noteHeard(list, 7, 300.5, -40.f, 100, 1100);   // weaker: frequency, level and bit rate stay; last heard moves
    CHECK(list.size() == 1 && list[0].hits == 2, "same station is one row, hits 2");
    CHECK(list[0].khz == 300.0 && list[0].levelDb == -30.f && list[0].bitRate == 200, "weaker hearing must not overwrite the strongest");
    CHECK(list[0].lastUnix == 1100, "last heard follows the newest hearing");
    noteHeard(list, 7, 301.0, -20.f, 100, 1200);   // stronger: takes frequency, level and bit rate
    CHECK(list[0].khz == 301.0 && list[0].levelDb == -20.f && list[0].bitRate == 100, "stronger hearing takes over");
    noteHeard(list, 12, 310.5, -25.f, 50, 1300);
    CHECK(list.size() == 2 && list[1].stationId == 12 && list[1].hits == 1, "a second station is a second row");

    if (fails) printf("test_dgps_scan FAILED: %d failure(s)\n", fails);
    else printf("test_dgps_scan OK\n");
    return fails ? 1 : 0;
}
