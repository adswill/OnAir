// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// VLF MSK station tracker: on after 2 reports, off after 2, rate change after 2 reports more than 8 % off the announced rate, no event for one odd report.
#include "dect2/x40/x40_msk_station.h"
#include <cstdio>
using namespace dect2::x40;
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

int main() {
    MskStationTracker t;
    const std::string k = "NAA, Cutler, USA";
    // one report is not enough to come on
    CHECK(t.update(k, true, 100).kind == MskStationEvent::None, "on after one report");
    auto e = t.update(k, true, 100);
    CHECK(e.kind == MskStationEvent::On && e.rateBd == 100 && e.key == k, "on after two reports");
    CHECK(t.on(k), "on state");
    // steady carrier, rate within 8 %: nothing
    for (int i = 0; i < 5; i++) CHECK(t.update(k, true, 103).kind == MskStationEvent::None, "wobble inside 8 %%");
    // one odd report at a new rate: no event; back to the announced rate resets the count
    CHECK(t.update(k, true, 200).kind == MskStationEvent::None, "one odd rate");
    CHECK(t.update(k, true, 100).kind == MskStationEvent::None, "back to rate");
    // two reports at 200: rate change
    CHECK(t.update(k, true, 200).kind == MskStationEvent::None, "first of two");
    e = t.update(k, true, 200);
    CHECK(e.kind == MskStationEvent::RateChanged && e.rateBd == 200, "rate change to 200");
    // carrier only (rate 0) while on: no event
    CHECK(t.update(k, true, 0).kind == MskStationEvent::None, "carrier only");
    // a single missing report does not switch off; two do
    CHECK(t.update(k, false, 0).kind == MskStationEvent::None, "one miss");
    CHECK(t.update(k, true, 200).kind == MskStationEvent::None, "back after one miss");
    CHECK(t.update(k, false, 0).kind == MskStationEvent::None, "miss 1");
    e = t.update(k, false, 0);
    CHECK(e.kind == MskStationEvent::Off && !t.on(k), "off after two misses");
    // off stays silent; a second station is independent
    CHECK(t.update(k, false, 0).kind == MskStationEvent::None, "silent while off");
    const std::string k2 = "DHO38, Rhauderfehn, Germany";
    t.update(k2, true, 50); CHECK(t.update(k2, true, 50).kind == MskStationEvent::On, "second station on");
    CHECK(t.on(k2) && !t.on(k), "stations are independent");
    printf(fails ? "x40 vlfnotify: %d FAILED\n" : "x40 vlfnotify: ok\n", fails);
    return fails ? 1 : 0;
}
