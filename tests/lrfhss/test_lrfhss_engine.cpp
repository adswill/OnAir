// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// LR-FHSS through the engine (setStandard(905)): the synthetic source sends LoRaWAN uplinks, the receiver reports through latestRx().
#include "dect2/lrfhss/lrfhss_rx.h"
#include "dect2/engine/engine.h"
#include <chrono>
#include <cstdio>
#include <thread>
using namespace dect2;
#include "../common/test_util.h"
#include "../common/test_long.h"

int main() {
    const ModeTuning mt = lrfhssTuning();
    CHECK(mt.stdMode == 905 && modeTuning(905) && modeTuningById("lrfhss") && modeTuningById("lrfhss")->stdMode == 905, "tuning table");
    Engine e;
    DeviceInfo dev;
    TuneSettings t;
    t.centerHz = mt.defMhz * 1e6;
    t.bandwidthMhz = mt.bandwidthMhz;
    t.sampleRate = mt.sampleRate;
    t.synth.mode = 905;
    t.synth.snrDb = 25;
    FileOptions fo;
    e.setStandard(905);
    CHECK(e.start(dev, t, fo), "engine start");
    CHECK(e.activeStandard() == 904, "active standard %d", e.activeStandard());
    RxTelemetry rx;
    uint64_t seq = 0;
    int reports = 0, wrong = 0;
    const auto t0 = std::chrono::steady_clock::now();
    auto passed = [&] { return reports > 5 && wrong == 0 && rx.lrfhss.blocksOk >= 2 && e.droppedSamples() == 0; };
    while (std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() < 60.0) {
        if (e.latestRx(rx, seq)) { seq = rx.seq; reports++; if (rx.standard != 904) wrong++; }
        if (!testLong() && passed()) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    const LrfhssTelemetry& p = rx.lrfhss;
    printf("  %d reports: %s\n", reports, lrfhssSummary(p).c_str());
    CHECK(reports > 5 && wrong == 0, "%d reports, %d wrong", reports, wrong);
    CHECK(p.blocksOk >= 2 && !p.packets.empty(), "%llu packets", (unsigned long long)p.blocksOk);
    if (!p.packets.empty()) {
        const LrfhssPacketRow& r = p.packets[0];
        CHECK(r.lorawan && (r.devAddr & 0xFFFFFF00u) == 0x26010100u && r.fport == 1 && r.hopCount > 0, "packet fields %08X port %d hops %d", (unsigned)r.devAddr, r.fport, r.hopCount);
    }
    CHECK(e.droppedSamples() == 0, "dropped %llu", (unsigned long long)e.droppedSamples());
    e.stop();
    return testSummary("lrfhss engine");
}
