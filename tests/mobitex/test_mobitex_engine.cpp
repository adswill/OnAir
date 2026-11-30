// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// MOBITEX through the engine (setStandard(912)): the synthetic source sends frames, the receiver reports through latestRx().
#include "dect2/mobitex/mobitex_rcv.h"
#include "dect2/mobitex/mobitex_tel.h"
#include "dect2/engine/engine.h"
#include <chrono>
#include <cstdio>
#include <thread>
using namespace dect2;
#include "../common/test_util.h"
#include "../common/test_long.h"

int main() {
    const ModeTuning mt = mobitexTuning();
    CHECK(mt.stdMode == 912 && modeTuning(912) && modeTuningById("mobitex") && modeTuningById("mobitex")->stdMode == 912, "tuning table");
    Engine e;
    DeviceInfo dev;
    TuneSettings t;
    t.centerHz = mt.defMhz * 1e6;
    t.bandwidthMhz = mt.bandwidthMhz;
    t.sampleRate = 2000000;
    t.synth.mode = 912;
    t.synth.snrDb = 25;
    FileOptions fo;
    e.setStandard(912);
    CHECK(e.start(dev, t, fo), "engine start");
    CHECK(e.activeStandard() == 911, "active standard %d", e.activeStandard());
    RxTelemetry rx;
    uint64_t seq = 0;
    int reports = 0, wrong = 0;
    const auto t0 = std::chrono::steady_clock::now();
    auto passed = [&] { return reports > 5 && wrong == 0 && rx.mobitexTel.blocksOk >= 2 && !rx.mobitexTel.frames.empty() && e.droppedSamples() == 0; };
    while (std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() < 60.0) {
        if (e.latestRx(rx, seq)) { seq = rx.seq; reports++; if (rx.standard != 911) wrong++; }
        if (!testLong() && passed()) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    const MobitexTelemetry& p = rx.mobitexTel;
    printf("  %d reports: %s\n", reports, mobitexSummary(p).c_str());
    CHECK(reports > 5 && wrong == 0, "%d reports, %d wrong", reports, wrong);
    CHECK(p.blocksOk >= 2 && !p.frames.empty(), "%llu blocks ok, %zu frames", (unsigned long long)p.blocksOk, p.frames.size());
    CHECK(e.droppedSamples() == 0, "dropped %llu", (unsigned long long)e.droppedSamples());
    e.stop();
    return testSummary("mobitex engine");
}
