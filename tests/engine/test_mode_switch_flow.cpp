// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Switching mode while the radio runs (stop, new standard, start at the new mode's own rate) must leave samples flowing: after every switch of
// ADS-B -> DMR -> FM -> DMR the spectrum frames keep coming, at the rate of the new mode, on the built-in test signal of that mode.
#include "dect2/engine/engine.h"
#include "dect2/engine/mode_tuning.h"
#include <chrono>
#include <cmath>
#include <cstdio>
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
    const char* ids[] = {"adsb", "dmr", "fm", "dmr", "adsb"};
    for (const char* id : ids) {
        const ModeTuning* m = modeTuningById(id);
        CHECK(m, "mode %s has a tuning", id);
        if (!m) continue;
        e.stop();   // what selectMode does first
        e.setStandard(m->stdMode);
        TuneSettings t;
        t.synth.mode = m->stdMode; t.sampleRate = m->sampleRate; t.bandwidthMhz = m->bandwidthMhz; t.centerHz = m->defMhz * 1e6;
        FileOptions fo;
        CHECK(e.start(dev, t, fo), "%s starts", id);
        CHECK(e.running(), "%s runs after the switch", id);
        uint64_t seq = 0;
        CHECK(frames(e, seq, 5, 5000), "%s: spectrum frames flow after the switch", id);
        CHECK(std::abs(e.radioRate() - m->sampleRate) < 1, "%s: the radio runs at the mode's rate %.0f (got %.0f)", id, m->sampleRate, e.radioRate());
    }
    e.stop();
    return testSummary("mode_switch_flow");
}
