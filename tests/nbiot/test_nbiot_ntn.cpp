// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// NB-IoT IoT NTN TDD cells (band 249, Iridium NTN Direct; 36.211 clause 4.4, 36.300): normal NB-IoT downlink signals sent only in an 8-subframe
// window every 9 frames (90 ms). The test cell is the standalone cell sent in that cycle (scene 4). Receiving it needs the NPSS integrated over the
// windows, the NSSS of the even window frames and the MIB-NB sub-blocks gathered across windows, within 2 s of signal. SIB1-NB is not read.
#include "dect2/nbiot/nbiot_gen.h"
#include "dect2/common/stable_random.h"
#include "dect2/nbiot/nbiot_phy.h"
#include "dect2/nbiot/nbiot_rx.h"
#include "dect2/nbiot/nbiot_tel.h"
#include "dect2/engine/engine.h"
#include "dect2/source/source.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <random>
#include <thread>
using namespace dect2;
using namespace dect2::nbiot;
#include "../common/test_util.h"

namespace {

constexpr double kSec = 2.0;   // the stated time: two seconds of signal

std::vector<cf32> signal(double snrDb, double cfoHz, double ppm, double rate, int skip) {
    SynthConfig sc;
    sc.snrDb = snrDb; sc.cfoHz = cfoHz; sc.sroPpm = ppm;
    sc.modeOpt[0] = 4;
    auto g = makeNbiotSynth(sc, rate);
    std::vector<cf32> junk((size_t)skip + 1);
    g->generate(junk.data(), junk.size());
    std::vector<cf32> x((size_t)(kSec * rate));
    g->generate(x.data(), x.size());
    return x;
}

// wantSfn: the n_f of the first whole frame of the capture (the generator starts at n_f 148; -1: only n_f mod 8 is checked)
bool run(const char* name, double snrDb, double cfoHz, double ppm, double rate, int skip, int wantSfn) {
    NbTestTruth t;
    nbiotTestCell(4, &t);
    const std::vector<cf32> x = signal(snrDb, cfoHz, ppm, rate, skip);
    SearchOpts o;
    o.maxCfoHz = 22500;
    o.ntn = true;
    const std::vector<CellResult> r = searchDecode(x.data(), x.size(), rate, 0, o);
    if (r.empty()) { printf("  %-30s no cell found\n", name); CHECK(false, "%s: no NTN cell", name); return false; }
    const CellResult& c = r[0];
    printf("  %-30s PCI %d, cfo %+.0f Hz, %+.1f ppm, NPSS %.1f NSSS %.1f, n_f mod 8 = %d, MIB %d (SFN %d, %d ports)\n", name, c.found.pci, c.found.cfoHz, c.found.clockPpm, c.found.npssScore,
           c.found.nsssScore, c.found.nfMod8, c.mib.ok, c.mib.sfn, c.mib.ports);
    CHECK(c.ntn && c.found.pci == t.pci, "%s: PCI %d, expected %d", name, c.found.pci, t.pci);
    CHECK(std::fabs(c.found.cfoHz - (cfoHz + t.rasterKhz * 1e3)) < 200, "%s: carrier offset %.0f Hz, expected %.0f", name, c.found.cfoHz, cfoHz + t.rasterKhz * 1e3);
    CHECK(c.mib.ok && c.mib.mib.mode == t.mode && c.mib.ports == t.ports && c.mib.mib.sched == t.sched && c.mib.mib.valueTag == 5 && c.mib.mib.hsfnLsb == 1, "%s: MIB-NB", name);
    // the SFN round-trips: n_f mod 8 from the NSSS always, the whole SFN (MSBs from the MIB-NB) where the expected frame is given
    if (c.mib.ok) CHECK(c.mib.sfn % 8 == c.found.nfMod8 && (wantSfn < 0 || c.mib.sfn == wantSfn), "%s: SFN of the first frame %d (n_f mod 8 %d), expected %d", name, c.mib.sfn, c.found.nfMod8, wantSfn);
    CHECK(!c.sib1Ok, "%s: SIB1-NB is not read in NTN mode", name);
    return true;
}

} // namespace

int main() {
    printf("IoT NTN 90 ms cycle cell (standalone test cell, %.0f s of signal)\n", kSec);
    run("clean, 20 dB", 20, 0, 0, 2e6, 12345, -1);
    run("+9 kHz, +20 ppm, 12 dB", 12, 9000, 20, 2e6, 12345, -1);
    run("-6 kHz, -30 ppm, 15 dB, 1.92 Msps", 15, -6000, -30, 1.92e6, 777, 149);
    // noise alone: no cell
    {
        std::mt19937 rng(11);
        dect2::normal_distribution<float> nd(0.f, 0.1f);
        std::vector<cf32> x((size_t)(kSec * 2e6));
        for (auto& v : x) v = cf32{nd(rng), nd(rng)};
        SearchOpts o; o.maxCfoHz = 22500; o.ntn = true;
        CHECK(searchDecode(x.data(), x.size(), 2e6, 0, o).empty(), "noise alone gives no NTN cell");
        const auto pr = probe(x.data(), x.size(), 2e6, {-300e3, 0, 300e3}, 22500, 4.6f, true);
        CHECK(pr.empty(), "the NTN probe on noise finds %zu points", pr.size());
    }
    // the receiver: band 249 selects NTN mode by itself, the panel data says NTN, MIB fields, no SIB1
    {
        const ModeTuning mt = nbiotTuning();
        Engine e;
        DeviceInfo dev;
        TuneSettings t;
        t.centerHz = 1621.2e6;
        t.bandwidthMhz = mt.bandwidthMhz;
        t.sampleRate = mt.sampleRate;
        t.synth.mode = 71;
        t.synth.snrDb = 20;
        t.synth.modeOpt[0] = 4;
        FileOptions fo;
        e.setStandard(71);
        CHECK(e.start(dev, t, fo), "engine start");
        RxTelemetry rx;
        uint64_t seq = 0;
        bool got = false;
        const auto t0 = std::chrono::steady_clock::now();
        while (std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() < 60.0 && !got) {
            if (e.latestRx(rx, seq)) { seq = rx.seq; for (const auto& c : rx.nbiot.cells) if (c.hasMib) got = true; }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        for (const auto& c : rx.nbiot.cells) printf("  cell PCI %d freq %.0f Hz ntn %d mib %d seen %d offset %.2f kHz cfo %.0f Hz\n", c.pci, c.freqHz, c.ntn, c.hasMib, (int)c.seen, c.offsetKhz, c.cfoHz);
        CHECK(got && rx.nbiot.cells.size() == 1, "NTN cell found through the engine (%zu cells)", rx.nbiot.cells.size());
        if (got && !rx.nbiot.cells.empty()) {
            const NbCell& c = rx.nbiot.cells[0];
            CHECK(c.ntn && c.pci == 100 && c.mode == 3 && c.ports == 1 && c.sched == 1 && c.valueTag == 5 && c.hsfnLsb == 1, "cell fields: NTN %d PCI %d mode %d sched %d", c.ntn, c.pci, c.mode, c.sched);
            CHECK(!c.hasSib1 && c.band == 249 && c.freqHz == 1621.2e6, "no SIB1, band %d, %.0f Hz", c.band, c.freqHz);
            CHECK(nbiotCellModeText(c) == "NTN, 90 ms cycle", "panel text '%s'", nbiotCellModeText(c).c_str());
        }
        e.stop();
    }
    printf(fails ? "nbiot ntn: %d FAILED\n" : "nbiot ntn: all passed\n", fails);
    return fails ? 1 : 0;
}
