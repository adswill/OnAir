// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// MUSE through the engine (setStandard(910)): the built-in test signal is a generated frame; the receiver must lock and deliver pictures.
#include "dect2/engine/engine.h"
#include "dect2/muse/muse_rx.h"
#include "dect2/muse/muse_tel.h"
#include <chrono>
#include <cstdio>
#include <thread>
using namespace dect2;
#include "../common/test_util.h"

int main() {
    const ModeTuning mt = museTuning();
    CHECK(mt.stdMode == 910 && modeTuning(910) && modeTuningById("muse") && modeTuningById("muse")->stdMode == 910, "tuning table");
    Engine e;
    DeviceInfo dev;
    TuneSettings t;
    t.centerHz = mt.defMhz * 1e6;
    t.bandwidthMhz = mt.bandwidthMhz;
    t.sampleRate = mt.sampleRate;
    t.synth.mode = 910;
    t.synth.snrDb = 40;
    FileOptions fo;
    e.setStandard(910);
    CHECK(e.start(dev, t, fo), "engine start");
    CHECK(e.activeStandard() == 909, "active standard %d", e.activeStandard());
    RxTelemetry rx;
    uint64_t seq = 0, fseq = 0;
    int reports = 0, wrong = 0, pics = 0, w = 0, h = 0;
    const auto t0 = std::chrono::steady_clock::now();
    while (std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() < 90.0) {
        if (e.latestRx(rx, seq)) { seq = rx.seq; reports++; if (rx.standard != 909) wrong++; }
        if (auto f = e.muse().frame(fseq)) { pics++; w = f->width; h = f->height; }
        if (rx.muse.state == 2 && rx.muse.frames >= 2 && pics >= 2) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    const MuseTelemetry& m = rx.muse;
    printf("  %d reports, %d pictures: %s\n", reports, pics, museSummary(m).c_str());
    CHECK(reports > 0 && wrong == 0, "%d reports, %d wrong", reports, wrong);
    CHECK(m.state == 2 && m.syncQuality > 0.9f, "state %d sync %.2f", m.state, m.syncQuality);
    CHECK(m.frames >= 2 && m.blocksOk >= 1, "frames %llu ok %llu", (unsigned long long)m.frames, (unsigned long long)m.blocksOk);
    CHECK(pics >= 2 && w == 1122 && h == 1032, "%d pictures %d x %d", pics, w, h);
    e.stop();
    return testSummary("muse engine");
}
