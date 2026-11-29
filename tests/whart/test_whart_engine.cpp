// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// WirelessHART through the engine (setStandard(909)): the synthetic source sends LoRaWAN uplinks, the receiver reports through latestRx().
#include "dect2/whart/whart_rx.h"
#include "dect2/whart/whart_tel.h"
#include "dect2/engine/engine.h"
#include <chrono>
#include <cstdio>
#include <thread>
using namespace dect2;
#include "../common/test_util.h"
#include "../common/test_long.h"

int main() {
    const ModeTuning mt = whartTuning();
    CHECK(mt.stdMode == 909 && modeTuning(909) && modeTuningById("whart") && modeTuningById("whart")->stdMode == 909, "tuning table");
    Engine e;
    DeviceInfo dev;
    TuneSettings t;
    t.centerHz = mt.defMhz * 1e6;
    t.bandwidthMhz = mt.bandwidthMhz;
    t.sampleRate = mt.sampleRate;
    t.synth.mode = 909;
    t.synth.snrDb = 25;
    FileOptions fo;
    e.setStandard(909);
    CHECK(e.start(dev, t, fo), "engine start");
    CHECK(e.activeStandard() == 908, "active standard %d", e.activeStandard());
    RxTelemetry rx;
    uint64_t seq = 0;
    int reports = 0, wrong = 0;
    const auto t0 = std::chrono::steady_clock::now();
    auto passed = [&] { return reports > 5 && wrong == 0 && rx.whart.blocksOk >= 5 && e.droppedSamples() == 0; };
    while (std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() < 60.0) {
        if (e.latestRx(rx, seq)) { seq = rx.seq; reports++; if (rx.standard != 908) wrong++; }
        if (!testLong() && passed()) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    const WhartTelemetry& p = rx.whart;
    printf("  %d reports: %s\n", reports, whartSummary(p).c_str());
    CHECK(reports > 5 && wrong == 0, "%d reports, %d wrong", reports, wrong);
    CHECK(p.blocksOk >= 5 && !p.networks.empty() && !p.devices.empty(), "%llu frames, %zu networks, %zu devices", (unsigned long long)p.blocksOk, p.networks.size(), p.devices.size());
    CHECK(e.droppedSamples() == 0, "dropped %llu", (unsigned long long)e.droppedSamples());
    e.stop();
    return testSummary("whart engine");
}
