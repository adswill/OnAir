// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// onair-hunt-probe: run the Hunt on a real radio from the command line and print what it found and how fast.
//   onair-hunt-probe <target> <loMHz> <hiMHz> [seconds] [passes]
// target: am, nfm, wfm, sweep, any, dmr ... (the Hunt's target ids). The first HackRF found is used.
#include "dect2/fastscan/hunt.h"
#include "dect2/sweep/sweep.h"
#include "dect2/source/source.h"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <map>
#include <string>

using namespace dect2;
using namespace dect2::fastscan;

int main(int argc, char** argv) {
    if (argc < 4) { std::fprintf(stderr, "usage: %s <target> <loMHz> <hiMHz> [seconds] [passes]\n", argv[0]); return 2; }
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    const std::string target = argv[1];
    const double lo = std::atof(argv[2]) * 1e6, hi = std::atof(argv[3]) * 1e6;
    const double secs = argc > 4 ? std::atof(argv[4]) : 20;
    const int passes = argc > 5 ? std::atoi(argv[5]) : 3;
    std::string err;
    auto devs = listHackrfDevices(err);
    if (devs.empty()) { std::fprintf(stderr, "no HackRF: %s\n", err.c_str()); return 1; }
    const DeviceInfo dev = devs[0];
    const RadioProfile prof = profileForBoard(dev.board + " " + dev.name, dev.maxRateHz);
    std::printf("radio %s, rate %.1f Msps\n", dev.name.c_str(), prof.rateHz / 1e6);
    std::map<long, HuntUnknown> unknown;
    for (int p = 0; p < passes; p++) {
        HuntConfig cfg;
        cfg.range.loHz = lo; cfg.range.hiHz = hi;
        cfg.target = target;
        cfg.maxSec = secs;
        cfg.calibrate = (p == 0);
        cfg.onUnknown = [&](const HuntUnknown& u) {   // merge by width, as the Hunt tab does
            const long key0 = std::lround(u.freqHz / 1e3);
            for (auto it = unknown.lower_bound(key0 - 400); it != unknown.end() && it->first <= key0 + 400; ++it) {
                HuntUnknown& x = it->second;
                if (std::fabs(x.freqHz - u.freqHz) < std::max(4000.0, (x.bwHz + u.bwHz) * 0.5)) { if (u.bwHz > x.bwHz) x.bwHz = u.bwHz; return; }
            }
            unknown[std::lround(u.freqHz / 1e3)] = u;
        };
        TuneSettings t;
        t.centerHz = lo; t.sampleRate = prof.rateHz; t.bandwidthMhz = prof.rateHz / 1e6;
        sweep::IqSweepSource src(dev, t);
        src.setFastReads(true);
        if (!src.open(err)) { std::fprintf(stderr, "open failed: %s\n", err.c_str()); return 1; }
        Hunter h(cfg, prof);
        HuntLock lk;
        std::atomic<bool> cancel{false};
        const auto t0 = std::chrono::steady_clock::now();
        const bool got = h.run(src, &cancel, lk, err);
        const double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        src.close();
        const HuntStats& s = h.stats();
        std::printf("pass %d: %s  wall %.2f s  hops %d  sweeps %d  candidates %d (false %d)  settle %.1f ms%s%s\n", p + 1,
                    got ? "LOCK" : "no lock", wall, s.hops, s.passes, s.candidates, s.falseCandidates, s.settleSec * 1e3,
                    err.empty() ? "" : "  err: ", err.c_str());
        if (got) std::printf("   -> %.4f MHz %s  snr %.1f dB  latency %.2f s  proof: %s\n", lk.freqHz / 1e6, lk.mode.c_str(), lk.snrDb, s.lockLatencySec, lk.proof.c_str());
        err.clear();
    }
    std::printf("signals listed: %zu\n", unknown.size());
    int k = 0;
    for (const auto& [key, u] : unknown) {
        if (k++ >= 400) { std::printf("   ...\n"); break; }
        std::printf("   %.4f MHz  snr %.1f  bw %.1f kHz  guess %s  %s\n", u.freqHz / 1e6, u.snrDb, u.bwHz / 1e3, u.guess.empty() ? "-" : u.guess.c_str(), u.evidence.c_str());
    }
    return 0;
}
