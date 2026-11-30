// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// APRS trend series (aprs_trend.h): the per-station store (order, NaN, window, cap, isolation) and the telemetry body parser.
#include "dect2/packet/aprs_trend.h"
#include <cmath>
#include <cstdio>
using namespace dect2;
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

static void store() {
    AprsTrendStore s;
    s.add("LY1ABC", "temp", 100, 10);
    s.add("LY1ABC", "temp", 400, 12);
    s.add("LY1ABC", "temp", 250, 11);          // out of order: goes between
    s.add("LY1ABC", "temp", 500, NAN);         // NaN: not stored
    s.add("LY2XYZ", "temp", 100, 99);          // another station: its own series
    const auto& t = s.get("LY1ABC", "temp");
    CHECK(t.size() == 3, "three points, got %zu", t.size());
    CHECK(t.size() == 3 && t[0].timeSec == 100 && t[1].timeSec == 250 && t[2].timeSec == 400, "oldest first");
    CHECK(t.size() == 3 && t[1].value == 11, "the out of order value kept");
    CHECK(s.get("LY2XYZ", "temp").size() == 1 && s.get("LY2XYZ", "temp")[0].value == 99, "stations kept apart");
    CHECK(s.get("LY1ABC", "wind").empty() && s.get("NOBODY", "temp").empty(), "unknown series is empty");
    const auto names = s.seriesOf("LY1ABC");
    CHECK(names.size() == 1 && names[0] == "temp", "series names");
    // the window: a point more than 24 h older than the newest goes
    s.add("LY1ABC", "temp", 100 + kTrendWindowSec + 10, 20);
    CHECK(s.get("LY1ABC", "temp").size() == 3 && s.get("LY1ABC", "temp")[0].timeSec == 250, "window drops the point 24 h older than the newest, keeps the rest");
    // the cap: at most kTrendMaxPoints, the newest kept
    AprsTrendStore c;
    for (size_t i = 0; i < kTrendMaxPoints + 50; i++) c.add("A", "p", (double)i, (double)i);
    const auto& cv = c.get("A", "p");
    CHECK(cv.size() == kTrendMaxPoints, "cap %zu", cv.size());
    CHECK(!cv.empty() && cv.back().value == (double)(kTrendMaxPoints + 49), "newest kept");
    s.shiftTimes(5);
    CHECK(s.get("LY1ABC", "temp")[0].timeSec == 255, "shiftTimes moves every point");
    s.clear();
    CHECK(s.empty() && s.get("LY2XYZ", "temp").empty(), "clear empties the store");
}

static void telemetry() {
    AprsTelemetryBody b;
    CHECK(aprsParseTelemetry("123,001,255,000,999,512,10101010", b), "full body parses");
    CHECK(b.seq == 123 && b.analog[0] == 1 && b.analog[1] == 255 && b.analog[3] == 999 && b.analog[4] == 512, "seq and analog values");
    CHECK(b.bits == 0xAA, "bits 10101010 = 170, got %d", b.bits);
    CHECK(aprsParseTelemetry("007,1,,3", b), "short body parses");
    CHECK(b.seq == 7 && b.analog[0] == 1 && std::isnan(b.analog[1]) && b.analog[2] == 3 && std::isnan(b.analog[3]) && b.bits == -1, "empty field is NaN, no bits");
    CHECK(aprsParseTelemetry("MIC,1,2,3,4,5,00000000", b) && b.seq == -1 && b.bits == 0, "MIC sequence is not a number");
    CHECK(aprsParseTelemetry("001,abc,2,3,4,5,1111111x", b) && std::isnan(b.analog[0]) && b.bits == -1, "bad analog and bad bits are left out");
    CHECK(!aprsParseTelemetry("1,2,3,4,5,6,7,8", b), "more than seven fields is refused");
}

int main() {
    store();
    telemetry();
    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails ? 1 : 0;
}
