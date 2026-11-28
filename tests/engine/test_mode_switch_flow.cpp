// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Switching mode while the radio runs (stop, new standard, start at the new mode's own rate) must leave samples flowing: after every switch of
// ADS-B -> DMR -> FM -> DMR the spectrum frames keep coming, at the rate of the new mode, on the built-in test signal of that mode.
#include "dect2/engine/engine.h"
#include "dect2/engine/mode_tuning.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <thread>
using namespace dect2;
#include "../common/test_util.h"

static bool frames(Engine& e, uint64_t& seq, int minNew, int ms) {
    int got = 0;
    const auto t0 = std::chrono::steady_clock::now();
    SpectrumFrame f;
    while (got < minNew && std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(ms)) {
        if (e.latestSpectrum(f, seq)) { seq = f.seq; got++; }
        else std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return got >= minNew;
}

int main() {
    Engine e;
    DeviceInfo dev; dev.kind = DeviceInfo::Synthetic; dev.name = "test signal";
    // FM has no ModeTuning: the app takes its rate from the bandwidth the user picks, not from a table. The test gives FM the rate the app
    // hands the engine for it: 2 Msps on a 200 kHz channel at 100 MHz, above FM's 500 ksps minimum (minSampleRateFor).
    const double kFmRate = 2e6, kFmBwMhz = 0.2, kFmCentreMhz = 100.0, kFmStd = 7;
    const char* ids[] = {"adsb", "dmr", "fm", "dmr", "adsb"};
    for (const char* id : ids) {
        const bool fm = std::strcmp(id, "fm") == 0;
        const ModeTuning* m = fm ? nullptr : modeTuningById(id);
        if (!fm) CHECK(m, "mode %s has a tuning", id);
        if (!fm && !m) continue;
        const int stdMode = fm ? static_cast<int>(kFmStd) : m->stdMode;
        const double rate = fm ? kFmRate : m->sampleRate;
        const double bwMhz = fm ? kFmBwMhz : m->bandwidthMhz;
        const double centreMhz = fm ? kFmCentreMhz : m->defMhz;
        CHECK(rate >= minSampleRateFor(stdMode, bwMhz), "%s: rate %.0f is at least the receiver's minimum", id, rate);
        e.stop();   // what selectMode does first
        e.setStandard(stdMode);
        TuneSettings t;
        t.synth.mode = stdMode; t.sampleRate = rate; t.bandwidthMhz = bwMhz; t.centerHz = centreMhz * 1e6;
        FileOptions fo;
        CHECK(e.start(dev, t, fo), "%s starts", id);
        CHECK(e.running(), "%s runs after the switch", id);
        uint64_t seq = 0;
        CHECK(frames(e, seq, 5, 5000), "%s: spectrum frames flow after the switch", id);
        CHECK(std::abs(e.radioRate() - rate) < 1, "%s: the radio runs at the mode's rate %.0f (got %.0f)", id, rate, e.radioRate());
    }
    e.stop();
    return testSummary("mode_switch_flow");
}
