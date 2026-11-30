// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// CW keying quality trend: points a second, speed unknown is skipped, a restart starts the series again, the newest 15 minutes are kept.
#include "dect2/cw/cw_keytrend.h"
#include <cmath>
#include <cstdio>
#include <limits>
#include "../common/test_util.h"

using dect2::cw::KeyMetric;
using dect2::cw::KeyTrend;

int main() {
    const double nan = std::numeric_limits<double>::quiet_NaN();
    {   // bad values are not points
        KeyTrend t;
        CHECK(!t.add(0, 0, 3, 3), "speed 0 is not a point");
        CHECK(!t.add(0, 20, nan, 3), "NaN ratio is not a point");
        CHECK(!t.add(0, 20, 3, -1), "negative gap is not a point");
        CHECK(!t.add(-1, 20, 3, 3), "negative time is not a point");
        CHECK(t.size() == 0, "no points after bad input");
        CHECK(t.add(0, 20, 3, 3), "a valid point is kept");
        CHECK(t.size() == 1, "one point");
    }
    {   // one point a second
        KeyTrend t;
        CHECK(t.add(0.0, 18, 3, 3), "first point");
        CHECK(!t.add(0.5, 18, 3, 3), "half a second later is skipped");
        CHECK(t.add(1.0, 18, 3, 3), "one second later is kept");
        CHECK(!t.add(1.2, 18, 3, 3), "0.2 s later is skipped");
        CHECK(t.add(2.0, 18, 3, 3), "two seconds later is kept");
        CHECK(t.size() == 3, "three points, got %zu", t.size());
    }
    {   // time going back starts the series again
        KeyTrend t;
        t.add(0, 20, 3, 3); t.add(1, 20, 3, 3); t.add(2, 20, 3, 3);
        CHECK(t.add(1.5, 25, 2.5, 4), "a restart point is kept");
        CHECK(t.size() == 1, "restart leaves one point, got %zu", t.size());
        CHECK(std::fabs(t.at(0).wpm - 25) < 1e-9, "the restart point is the one added");
    }
    {   // the newest 15 minutes only
        KeyTrend t;
        for (int i = 0; i < 1000; ++i) t.add(i, 20, 3, 3);
        CHECK(t.size() == KeyTrend::kMax, "capped at %zu, got %zu", KeyTrend::kMax, t.size());
        CHECK(std::fabs(t.at(0).sec - (1000 - KeyTrend::kMax)) < 1e-9, "the oldest kept point is the first of the newest");
    }
    {   // series and means
        KeyTrend t;
        t.add(0, 16, 2.8, 3.2); t.add(1, 20, 3.2, 2.8);
        std::vector<double> xs, ys;
        t.series(KeyMetric::Wpm, xs, ys);
        CHECK(xs.size() == 2 && ys.size() == 2, "series has one x and one y per point");
        CHECK(std::fabs(ys[1] - 20) < 1e-9 && std::fabs(xs[1] - 1) < 1e-9, "series values");
        t.series(KeyMetric::DashRatio, xs, ys);
        CHECK(std::fabs(ys[0] - 2.8) < 1e-9, "ratio series");
        t.series(KeyMetric::GapDots, xs, ys);
        CHECK(std::fabs(ys[0] - 3.2) < 1e-9, "gap series");
        const dect2::cw::KeyMeans m = t.means();
        CHECK(std::fabs(m.wpm - 18) < 1e-9 && std::fabs(m.dashRatio - 3.0) < 1e-9 && std::fabs(m.gapDots - 3.0) < 1e-9, "means");
        CHECK(KeyTrend::kIdealDashRatio == 3.0 && KeyTrend::kIdealGapDots == 3.0, "ideal is 1:3 and 3 dots");
    }
    {   // empty series
        KeyTrend t;
        std::vector<double> xs{1}, ys{1};
        t.series(KeyMetric::Wpm, xs, ys);
        CHECK(xs.empty() && ys.empty(), "empty series");
        const dect2::cw::KeyMeans m = t.means();
        CHECK(m.wpm == 0 && m.dashRatio == 0 && m.gapDots == 0, "empty means are zero");
    }
    return testSummary("cw_keytrend");
}
