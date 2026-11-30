// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Reading trend of one wireless M-Bus meter (wmbus_trend.h): the ring keeps the newest readings, a repeated or older frame is
// ignored, the change and the rate per hour come from the readings since the register last stepped back.
#include "dect2/wmbus/wmbus_trend.h"
#include <cmath>
#include "../common/test_util.h"
using namespace dect2;

// a repeated or older frame is not a new reading
static bool dedup() {
    WmbusTrend w(4);
    const bool a = w.push(100, 1, "m3");
    const bool b = w.push(100, 1, "m3");
    const bool c = w.push(50, 0, "m3");
    const bool d = w.push(200, 2, "m3");
    return a && !b && !c && d && w.size() == 2;
}

int main() {
    CHECK([] {   // the ring keeps the newest readings, oldest first
        WmbusTrend w(4);
        for (int i = 1; i <= 6; i++) w.push(1000 * i, i, "m3");
        return w.size() == 4 && w.capacity() == 4 && w.at(0).value == 3 && w.at(3).value == 6 && w.at(0).t == 3000;
    }(), "ring keeps the last 4 readings, oldest first");
    CHECK(dedup(), "only strictly newer readings are kept");
    CHECK([] { WmbusTrend w; double r = 0; return !w.delta(r) && w.size() == 0; }(), "empty: no change");
    CHECK([] { WmbusTrend w; w.push(0, 5, "m3"); double r = 0; return !w.delta(r) && !w.ratePerHour(r); }(), "one reading: no change, no rate");
    CHECK([] {   // 12.0 m3 at 1 h and 14.0 m3 at 3 h: change 2, rate 1 per hour
        WmbusTrend w;
        w.push(0, 12.0, "m3"); w.push(3600, 13.0, "m3"); w.push(10800, 14.0, "m3");
        double d = 0; double r = 0;
        return w.delta(d) && std::fabs(d - 2.0) < 1e-9 && w.ratePerHour(r) && std::fabs(r - 2.0 / 3.0) < 1e-9;
    }(), "change and rate per hour");
    CHECK([] {   // the register steps back (meter replaced): only the readings after the step count
        WmbusTrend w;
        w.push(0, 100, "m3"); w.push(3600, 105, "m3"); w.push(7200, 3, "m3"); w.push(10800, 4, "m3");
        double d = 0; double r = 0;
        return w.delta(d) && std::fabs(d - 1.0) < 1e-9 && w.ratePerHour(r) && std::fabs(r - 1.0) < 1e-9;
    }(), "a step back starts the change again");
    CHECK([] {   // a step back right at the newest reading leaves no run to measure
        WmbusTrend w;
        w.push(0, 100, "m3"); w.push(3600, 50, "m3");
        double d = 0;
        return !w.delta(d);
    }(), "a step back at the newest reading: no change yet");
    CHECK([] {   // after the ring wraps, the change still runs oldest to newest
        WmbusTrend w(3);
        for (int i = 0; i < 5; i++) w.push(3600 * i, 10 + 2 * i, "kWh");
        double d = 0; double r = 0;
        return w.size() == 3 && w.at(0).value == 14 && w.delta(d) && std::fabs(d - 4.0) < 1e-9 && w.ratePerHour(r) && std::fabs(r - 2.0) < 1e-9;
    }(), "change after the ring wraps");
    CHECK([] { WmbusTrend w(3); w.push(0, 1, "m3"); w.push(10, 2, "m3"); w.clear(); return w.size() == 0 && w.push(5, 9, "m3") && w.size() == 1; }(), "clear empties the ring");
    CHECK([] { WmbusTrend w(5); w.push(0, 1.5, "m3"); w.push(1, 2.5, "m3"); auto v = w.values(); return v.size() == 2 && v[0] == 1.5f && v[1] == 2.5f; }(), "values for a plot");
    return testSummary("wmbus trend");
}
