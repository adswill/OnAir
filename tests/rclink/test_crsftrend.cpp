// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The Crossfire level trend: each report is sampled once, the window keeps the newest reports, and a new capture starts the series again.
#include "dect2/rclink/rc_trend.h"
using namespace dect2;
#include "../common/test_util.h"

int main() {
    {
        ReportTrend t(60);
        t.add(2.0, -80.f);
        t.add(2.0, -80.f);                                    // the same report offered again adds nothing
        CHECK(t.size() == 1, "a repeated report is sampled once, got %zu", t.size());
        t.add(4.0, -75.f);
        for (int i = 0; i < 10; i++) t.add(4.0, -75.f);       // the list stands still on the newest report
        CHECK(t.size() == 2, "reports are added once each, got %zu", t.size());
        const auto v = t.values();
        CHECK(v.size() == 2 && v[0] == -80.f && v[1] == -75.f, "levels oldest first");
        t.add(6.0, -70.f);
        CHECK(t.values().back() == -70.f && t.size() == 3, "a new report extends the series");
        t.add(100.0, -60.f);                                  // the first three fell out of the 60 s window
        CHECK(t.size() == 1 && t.values()[0] == -60.f, "the window keeps only the newest reports, got %zu", t.size());
        t.add(1.0, -90.f);                                    // time went back by more than a second: a new capture
        CHECK(t.size() == 1 && t.values()[0] == -90.f, "a new capture starts the series again");
        t.clear();
        CHECK(t.size() == 0, "clear empties the series");
        t.add(1.0, -85.f);                                    // after a clear the first report is taken again
        CHECK(t.size() == 1 && t.values()[0] == -85.f, "a report after clear is sampled");
    }
    return testSummary("crsftrend");
}
