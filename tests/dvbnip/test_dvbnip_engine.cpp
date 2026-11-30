// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// DVB-NIP through the engine (setStandard(906)): the synthetic source plays the test stream in DVB-S2, the receiver reports through latestRx().
#include "dect2/dvbnip/dvbnip_rx.h"
#include "dect2/engine/engine.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>
using namespace dect2;
#include "../common/test_util.h"
#include "../common/test_long.h"

int main() {
    const ModeTuning mt = dvbnipTuning();
    CHECK(mt.stdMode == 906 && modeTuning(906) && modeTuningById("dvbnip") && modeTuningById("dvbnip")->stdMode == 906, "tuning table");
    Engine e;
    DeviceInfo dev;
    dev.kind = DeviceInfo::Synthetic;
    dev.name = "synthetic";
    TuneSettings t;
    t.centerHz = 1500e6;
    t.bandwidthMhz = 8;
    t.sampleRate = 10e6;
    t.synth.mode = 906;
    t.synth.snrDb = 20;
    FileOptions fo;
    e.setStandard(906);
    CHECK(e.start(dev, t, fo), "engine start");
    CHECK(e.activeStandard() == 905, "active standard %d", e.activeStandard());
    RxTelemetry rx;
    uint64_t seq = 0;
    int reports = 0, wrong = 0;
    const auto t0 = std::chrono::steady_clock::now();
    auto passed = [&] {
        const DvbNipTelemetry& n = rx.dvbnip;
        return reports > 5 && wrong == 0 && n.announcement && n.haveNif && n.haveSif && n.haveGateway && n.serviceCount >= 1 && !n.files.empty();
    };
    while (std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() < 90.0) {
        if (e.latestRx(rx, seq)) { seq = rx.seq; reports++; if (rx.standard != 905) wrong++; }
        if (!testLong() && passed()) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    const DvbNipTelemetry& p = rx.dvbnip;
    printf("  %d reports: %s\n", reports, dvbnipSummary(p).c_str());
    CHECK(reports > 5 && wrong == 0, "%d reports, %d wrong", reports, wrong);
    CHECK(p.announcement && p.haveNif && p.haveSif && p.haveGateway, "announcement documents: nif %d sif %d gateway %d", (int)p.haveNif, (int)p.haveSif, (int)p.haveGateway);
    CHECK(p.serviceCount >= 1 && !p.files.empty() && p.ipPackets > 0, "%zu services, %zu files, %llu IP packets", p.serviceCount, p.files.size(), (unsigned long long)p.ipPackets);
    if (!std::getenv("CI")) CHECK(e.droppedSamples() == 0, "dropped %llu", (unsigned long long)e.droppedSamples());
    e.stop();
    return testSummary("dvbnip engine");
}
