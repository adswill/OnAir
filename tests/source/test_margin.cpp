// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Signal margin (estimate vs threshold, unit conversions, table lookup, trend) and the one-click optimiser's search on a fake radio whose decode score
// depends on gain with an overload cliff.
#include "dect2/source/margin.h"
#include "dect2/source/optimise.h"
#include <cmath>
#include <cstdio>
using namespace dect2;

#include "../common/test_util.h"

static double fakeScore(double gain, double rate, bool& over) {   // peaks at 30 dB gain, overloads from 45 dB; a rate of 2 MHz is 3 dB better than 1 MHz
    over = gain >= 45;
    return 20 - std::fabs(gain - 30) * 0.4 + (rate >= 2e6 ? 3 : 0) + (over ? 8 : 0);   // the overloaded step reads deceptively high
}

static void run(SignalOptimiser& o, double g, double r) {
    int guard = 0;
    SignalOptimiser::Settings s = o.current();
    while (o.active() && guard++ < 200) {
        bool over;
        const double sc = fakeScore(s.gainDb, s.rateHz, over);
        o.update({sc, over, true});
        s = o.current();
    }
    (void)g; (void)r;
}

int main() {
    // computeMargin
    Threshold t = thresholdFor(0);
    CHECK(!t.estimated && t.db == 6.0, "T2 threshold measured");
    Margin m = computeMargin(12, QUnit::Snr, t);
    CHECK(m.valid && std::fabs(m.db - 6) < 1e-9 && m.level == MarginLevel::Green && marginText(m) == "6 dB to spare", "green: %s", marginText(m).c_str());
    m = computeMargin(7, QUnit::Snr, t);
    CHECK(m.level == MarginLevel::Amber && marginText(m) == "1 dB: about to lose it", "amber: %s", marginText(m).c_str());
    m = computeMargin(4, QUnit::Snr, t);
    CHECK(m.level == MarginLevel::Red && marginText(m) == "below threshold", "red");
    CHECK(!computeMargin(NAN, QUnit::Snr, t).valid, "nan is invalid");
    // unit conversions: C/N0 60 dBHz in 1 MHz = 0 dB SNR; Eb/N0 3 dB at 100 kbit/s in 200 kHz = 0 dB
    double o;
    CHECK(convertQ(70, QUnit::Cn0, QUnit::Snr, 1e6, 0, o) && std::fabs(o - 10) < 1e-9, "cn0 -> snr %g", o);
    CHECK(convertQ(10, QUnit::Snr, QUnit::Cn0, 1e6, 0, o) && std::fabs(o - 70) < 1e-9, "snr -> cn0");
    CHECK(convertQ(3, QUnit::EbN0, QUnit::Snr, 200e3, 100e3, o) && std::fabs(o - (3 + 10 * std::log10(0.5))) < 1e-9, "eb/n0 -> snr %g", o);
    CHECK(!convertQ(3, QUnit::Cn0, QUnit::Snr, 0, 0, o), "no bandwidth, no conversion");
    Threshold tc; tc.db = 40; tc.unit = QUnit::Cn0; tc.bwHz = 1e6;   // threshold given in dBHz, estimate in SNR
    m = computeMargin(12, QUnit::Snr, tc);
    CHECK(m.valid && std::fabs(m.db - (72 - 40)) < 1e-9, "margin across units %g", m.db);
    // table
    CHECK(thresholdFor(2).db == 15.0 && !thresholdFor(2).estimated, "ATSC measured");
    CHECK(thresholdFor(9999).estimated && thresholdFor(9999).db == 8, "unknown standard: class default, estimated");
    CHECK(thresholdFor(13).estimated && thresholdFor(13).db == 12, "ADS-B class");
    RxTelemetry rx;
    CHECK(!marginFor(rx).valid, "unlocked: no margin");
    rx.standard = 0; rx.dataValid = true; rx.dataSnrDb = 9;
    CHECK(marginFor(rx).valid && marginFor(rx).level == MarginLevel::Green, "locked T2 margin");
    // trend
    MarginTrend tr;
    for (int i = 0; i < 10; i++) tr.add(i, 10 - 0.5 * i);
    CHECK(std::string(tr.word()) == "falling", "falling trend");
    MarginTrend tr2;
    for (int i = 0; i < 10; i++) tr2.add(i, 5);
    CHECK(std::string(tr2.word()) == "steady", "steady trend");

    // optimiser: gains 10..60 step 5, then rates; start at 50 dB (overloaded)
    std::vector<OptCandidate> c;
    for (double g = 10; g <= 60; g += 5) c.push_back({OptCandidate::Gain, g});
    c.push_back({OptCandidate::Rate, 2e6});
    SignalOptimiser opt2;
    opt2.start(c, 50, 1e6, 0);
    { bool over; opt2.update({fakeScore(50, 1e6, over), over, true}); }   // the start measurement
    run(opt2, 50, 1e6);
    CHECK(opt2.finished() && opt2.improved(), "optimiser finished and improved");
    CHECK(std::fabs(opt2.current().gainDb - 30) < 1e-9, "best gain 30, got %g", opt2.current().gainDb);
    CHECK(opt2.verdict().find("overloaded") != std::string::npos, "verdict names overload: %s", opt2.verdict().c_str());
    // nothing helps: start already at the optimum with rate already best -> restore
    std::vector<OptCandidate> c2 = {{OptCandidate::Gain, 25}, {OptCandidate::Gain, 35}};
    SignalOptimiser opt3;
    opt3.start(c2, 30, 2e6, 0);
    { bool over; opt3.update({fakeScore(30, 2e6, over), over, true}); }
    run(opt3, 30, 2e6);
    CHECK(opt3.finished() && !opt3.improved() && opt3.current().gainDb == 30, "no gain: restored start");
    // cancel restores
    SignalOptimiser opt4;
    opt4.start(c, 50, 1e6, 0);
    { bool over; opt4.update({fakeScore(50, 1e6, over), over, true}); opt4.update({fakeScore(10, 1e6, over), over, true}); }
    CHECK(opt4.cancel() && opt4.current().gainDb == 50 && !opt4.active(), "cancel restores start");
    // no lock anywhere: plain words about the antenna
    SignalOptimiser opt5;
    opt5.start(c2, 30, 1e6, 0);
    opt5.update({0, false, false}); opt5.update({0, false, false}); opt5.update({0, false, false});
    CHECK(opt5.finished() && opt5.verdict().find("antenna") != std::string::npos, "no-lock verdict: %s", opt5.verdict().c_str());
    // OptimiseRun against a fake radio with a margin peak at 30 dB gain; overloads from 45 dB; the clock runs at 10 Hz
    {
        auto drive = [&](OptimiseRun& r, double& gain, double& t, double stopAt) {
            while (r.active() && t < stopAt) {
                bool over;
                const double sc = fakeScore(gain, 1e6, over);
                if (r.tick(t, {true, sc, over})) gain = r.gainDb();
                t += 0.1;
            }
        };
        OptimiseRun r;
        double gain = 50, t = 0;
        r.start(t, gain, 10, 60, 5);
        drive(r, gain, t, 1e4);
        CHECK(r.finished() && r.improved(), "run finished and improved");
        CHECK(std::fabs(gain - 30) < 1e-9, "run lands on the peak, got %g", gain);
        CHECK(r.progress() > 0.99, "progress complete");
        OptimiseRun rc;
        gain = 50; t = 0;
        rc.start(t, gain, 10, 60, 5);
        drive(rc, gain, t, 20);   // part way: the gain has moved off the start
        CHECK(rc.active() && gain != 50, "cancel test: search under way, gain %g", gain);
        CHECK(rc.cancel(), "cancel while running");
        gain = rc.gainDb();
        CHECK(gain == 50 && !rc.active(), "cancel restores the start gain, got %g", gain);
    }
    printf(fails ? "margin tests FAILED (%d)\n" : "margin tests passed\n", fails);
    return fails ? 1 : 0;
}
