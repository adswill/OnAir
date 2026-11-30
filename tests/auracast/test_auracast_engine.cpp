// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Auracast through the engine (setStandard(904)): the synthetic source sends one broadcast's announcement and periodic train on a 16 Msps capture centred
// on 2440 MHz; the receiver reports its name and codec settings through latestRx().
#include "dect2/auracast/auracast_rx.h"
#include "dect2/engine/engine.h"
#include <chrono>
#include <cstdio>
#include <thread>
using namespace dect2;
#include "../common/test_util.h"
#include "../common/test_long.h"

int main() {
    const ModeTuning mt = auracastTuning();
    CHECK(mt.stdMode == 904 && modeTuning(904) && modeTuningById("auracast") && modeTuningById("auracast")->stdMode == 904, "tuning table");
    Engine e;
    DeviceInfo dev;
    TuneSettings t;
    t.centerHz = mt.defMhz * 1e6;
    t.bandwidthMhz = mt.bandwidthMhz;
    t.sampleRate = mt.sampleRate;
    t.synth.mode = 904;
    t.synth.snrDb = 30;
    FileOptions fo;
    e.setStandard(904);
    CHECK(e.start(dev, t, fo), "engine start");
    CHECK(e.activeStandard() == 903, "active standard %d", e.activeStandard());
    RxTelemetry rx;
    uint64_t seq = 0;
    int reports = 0, wrong = 0;
    const auto t0 = std::chrono::steady_clock::now();
    auto passed = [&] { return reports > 5 && wrong == 0 && !rx.auracast.broadcasts.empty() && rx.auracast.broadcasts[0].name == "OnAir Auracast" && e.droppedSamples() == 0; };
    while (std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() < 60.0) {
        if (e.latestRx(rx, seq)) { seq = rx.seq; reports++; if (rx.standard != 903) wrong++; }
        if (!testLong() && passed()) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    const AuracastTelemetry& p = rx.auracast;
    printf("  %d reports: %s\n", reports, auracastSummary(p).c_str());
    CHECK(reports > 5 && wrong == 0, "%d reports, %d wrong", reports, wrong);
    CHECK(!p.broadcasts.empty(), "no broadcast heard");
    if (!p.broadcasts.empty()) CHECK(p.broadcasts[0].name == "OnAir Auracast" && p.broadcasts[0].hasBase, "broadcast name '%s'", p.broadcasts[0].name.c_str());
    CHECK(e.droppedSamples() == 0, "dropped %llu", (unsigned long long)e.droppedSamples());
    e.stop();
    return testSummary("auracast engine");
}
