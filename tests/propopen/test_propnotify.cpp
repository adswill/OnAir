// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// OpeningDetector (propagation beacon openings): start after 2 heard checks, end after 2 checks below margin - hysteresis,
// single readings and readings inside the hysteresis band change nothing, NaN counts as not heard.
#include "dect2/propopen/opening_detect.h"
#include <cmath>
#include <vector>
using namespace dect2::propopen;
#include "../common/test_util.h"

static std::vector<OpeningEvent> run(OpeningDetector& d, const std::vector<double>& xs) {
    std::vector<OpeningEvent> ev;
    for (double x : xs) ev.push_back(d.update(x));
    return ev;
}
static int count(const std::vector<OpeningEvent>& ev, OpeningEvent want) {
    int n = 0;
    for (auto e : ev) if (e == want) n++;
    return n;
}

int main() {
    const double kNaN = std::nan("");
    // margin 6 dB, hysteresis 3 dB: starts at >= 6, ends below 3, checks = 2
    {
        OpeningDetector d;
        auto ev = run(d, {10, 10});
        CHECK(ev[0] == OpeningEvent::None && ev[1] == OpeningEvent::Started, "two heard checks start the opening on the second");
        CHECK(d.open(), "detector reports open after the start");
    }
    {
        OpeningDetector d;
        auto ev = run(d, {10, 0, 10, 0, 10});
        CHECK(count(ev, OpeningEvent::Started) == 0, "heard readings broken by a miss never reach two in a row");
        CHECK(!d.open(), "not open after alternating readings");
    }
    {
        OpeningDetector d;
        auto ev = run(d, {6, 6});
        CHECK(count(ev, OpeningEvent::Started) == 1, "exactly the margin counts as heard");
    }
    {
        OpeningDetector d;
        auto ev = run(d, {4, 4, 4, 5, 5});
        CHECK(count(ev, OpeningEvent::Started) == 0, "readings between the thresholds do not start an opening");
    }
    {
        OpeningDetector d;
        run(d, {10, 10});
        auto ev = run(d, {-5, -5});
        CHECK(ev[1] == OpeningEvent::Ended, "two readings below margin minus hysteresis end the opening on the second");
        CHECK(!d.open(), "detector reports closed after the end");
    }
    {
        OpeningDetector d;
        run(d, {10, 10});
        auto ev = run(d, {4, 4, 4, 3, 3, 4});
        CHECK(count(ev, OpeningEvent::Ended) == 0, "readings in the hysteresis band (and exactly 3 dB) keep the opening open");
        CHECK(d.open(), "still open inside the hysteresis band");
    }
    {
        OpeningDetector d;
        run(d, {10, 10});
        auto ev = run(d, {-5, 10, -5, 10});
        CHECK(count(ev, OpeningEvent::Ended) == 0, "one low reading inside an opening does not end it");
        CHECK(d.open(), "still open after isolated low readings");
    }
    {
        OpeningDetector d;
        run(d, {10, 10});
        auto ev = run(d, {kNaN, kNaN});
        CHECK(ev[1] == OpeningEvent::Ended, "NaN (not heard) counts toward an end");
    }
    {
        OpeningDetector d;
        auto ev = run(d, {kNaN, kNaN, 10, 10});
        CHECK(count(ev, OpeningEvent::Started) == 1 && ev[3] == OpeningEvent::Started, "NaN before a heard run does not stop the start");
    }
    {
        OpeningDetector d({6.0, 3.0, 1});
        auto ev = run(d, {10});
        CHECK(ev[0] == OpeningEvent::Started, "checks = 1 starts on the first heard reading");
    }
    {
        OpeningDetector d({6.0, 3.0, 0});
        auto ev = run(d, {10});
        CHECK(ev[0] == OpeningEvent::Started, "checks below 1 is clamped to 1");
    }
    {
        // a full cycle: start, end, start again
        OpeningDetector d;
        auto ev = run(d, {10, 10, 10, -5, -5, -5, 10, 10});
        CHECK(count(ev, OpeningEvent::Started) == 2 && count(ev, OpeningEvent::Ended) == 1, "two openings and one end over a full cycle");
        CHECK(ev[1] == OpeningEvent::Started && ev[4] == OpeningEvent::Ended && ev[7] == OpeningEvent::Started, "events land on the second check of each run");
    }
    {
        OpeningDetector d;
        run(d, {10});
        d.reset();
        auto ev = run(d, {10});
        CHECK(count(ev, OpeningEvent::Started) == 0 && !d.open(), "reset clears the pending heard run");
    }
    return testSummary("propnotify");
}
