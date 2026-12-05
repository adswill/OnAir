// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// #771: the COSPAS-SARSAT burst search took 60-200 ms inside feed(), on the thread that feeds the waterfall and the audio, so every burst froze
// both (the stutter). With setAsyncSearch(true) (what the engine sets) no feed() may take long, and every beacon of the test signal must still be
// decoded with its exact hex ID, at the rates RTL-SDR and SDRplay radios run, narrow and with the whole-capture search.
#include "dect2/sarsat/sarsat_gen.h"
#include "dect2/sarsat/sarsat_rx.h"
#include "dect2/sarsat/sarsat_tel.h"
#include <algorithm>
#include <chrono>
#include <ctime>
#include <cstdio>
#include <set>
#include <string>
#include <thread>
#include <vector>
using namespace dect2;
#include "../common/test_util.h"

static void run(double rate, bool wide, bool async, double& worstMs, long& worstAt, std::set<std::string>& ids) {
    SarsatReceiver rx;
    rx.configure(rate);
    rx.setWideSearch(wide);
    rx.setAsyncSearch(async);
    rx.setSignalOffset(-sarsatTuning().tuneOffsetHz);
    SynthConfig cfg;
    cfg.snrDb = 20;
    auto syn = makeSarsatSynth(cfg, rate);
    std::vector<cf32> buf(16384);
    SarsatTelemetry t;
    uint64_t seq = 0;
    worstMs = 0;
    worstAt = -1;
    long call = 0;
    auto pump = [&](bool gen) {
        if (gen) syn->generate(buf.data(), buf.size()); else std::fill(buf.begin(), buf.end(), cf32(0, 0));
        // CPU time of this thread, not wall time: a busy CI runner can park the thread for 100 ms in the middle of a feed, which says nothing about the code
        const auto cpu = [] { timespec ts; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts); return ts.tv_sec * 1e3 + ts.tv_nsec * 1e-6; };
        const double t0 = cpu();
        rx.feed(buf.data(), buf.size());
        const double ms = cpu() - t0;
        // the first calls set up buffers and FFT plans; the search runs over and over, so a search inside feed() still shows up later
        if (ms > 20.0) printf("  rate %.0f wide %d: feed call %ld took %.1f ms\n", rate, wide ? 1 : 0, call, ms);
        if (call++ >= 4 && ms > worstMs) { worstMs = ms; worstAt = call - 1; }
        SarsatTelemetry n;
        if (rx.telemetry(n, seq)) { seq = n.seq; t = n; }
    };
    for (double d = 0; d < 40.0 * rate; d += (double)buf.size()) pump(true);
    for (int k = 0; k < 40; k++) { std::this_thread::sleep_for(std::chrono::milliseconds(50)); pump(false); }   // the last results of the worker
    for (const SarsatEntry& e : t.log) ids.insert(e.b.hexId);
}

int main() {
    for (double rate : {256000.0, 2048000.0}) {
        for (bool wide : {false, true}) {
            double worst = 0;
            long at = -1;
            std::set<std::string> ids;
            run(rate, wide, true, worst, at, ids);
            size_t want = 0;
            std::set<std::string> known;
            for (const sarsat::Spec& w : sarsat::testBeacons()) { std::vector<uint8_t> b = sarsat::encode(w); sarsat::Beacon r; sarsat::decode(b, r); known.insert(r.hexId); }
            for (const auto& i : ids) want += known.count(i);
            printf("rate %.0f wide %d: longest feed %.1f ms (call %ld), %zu beacons\n", rate, wide ? 1 : 0, worst, at, want);
            CHECK(worst < 40.0, "rate %.0f wide %d: feed call %ld took %.1f ms (the search must not run in feed())", rate, wide ? 1 : 0, at, worst);
            CHECK(want >= 3, "rate %.0f wide %d: only %zu test beacons decoded", rate, wide ? 1 : 0, want);
        }
    }
    return testSummary("sarsat_async");
}
