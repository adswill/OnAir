// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The motion fields of the 802.11p vehicle map (BSM speed and heading, the CAM station type, unavailable values) and the family to active standard mapping its tab checks. Pure logic, no signal needed.
#include "dect2/avroad/avroad_proto.h"
#include "dect2/avroad/avroad_rx.h"
#include <cmath>
#include <cstdio>
#include <cstring>

using namespace dect2::avroad;

static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

int main() {
    // BSM TransmissionAndSpeed: 0.02 m/s steps, 8191 = unavailable
    CHECK(bsmSpeedMs(0) == 0.0f, "speed 0");
    CHECK(std::fabs(bsmSpeedMs(1000) - 20.0f) < 1e-4f, "speed 1000 is 20 m/s, got %.4f", bsmSpeedMs(1000));
    CHECK(bsmSpeedMs(8191) < 0, "speed 8191 is unavailable");

    // BSM Heading: 0.0125 degree steps, 28801 = unavailable; the published example's 22000 is 275 degrees
    CHECK(std::fabs(bsmHeadingDeg(22000) - 275.0f) < 1e-3f, "heading 22000 is 275 deg, got %.3f", bsmHeadingDeg(22000));
    CHECK(std::fabs(bsmHeadingDeg(28800) - 360.0f) < 1e-3f, "heading 28800 is 360 deg");
    CHECK(bsmHeadingDeg(28801) < 0, "heading 28801 is unavailable");

    // CAM station type names: 5 car, 15 roadside unit, out of range unnamed
    CHECK(std::strcmp(stationTypeName(5), "car") == 0, "station type 5 is car");
    CHECK(std::strcmp(stationTypeName(15), "roadside unit") == 0, "station type 15 is roadside unit");
    CHECK(std::strcmp(stationTypeName(16), "?") == 0, "station type 16 is unnamed");

    // 802.11p is family 407 = variant 7; its active standard is family + 1 = 408, and the tab's live check is 401 + variant
    CHECK(variantOfActive(408) == 7, "active standard 408 is variant 7, got %d", variantOfActive(408));
    CHECK(401 + 7 == 408, "the 802.11p tab's live check");
    for (int v = 0; v < (int)kNumVariants; v++) CHECK(variantOfActive(401 + v) == v, "variant %d round trip", v);
    CHECK(variantOfActive(400) == -1, "family 400 is not an active standard");

    if (fails) { printf("%d failures\n", fails); return 1; }
    printf("avroad_motion: all checks passed\n");
    return 0;
}
