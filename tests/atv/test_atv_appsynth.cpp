// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The app's own path for the analog TV test signal: the synthetic source at real time (pace 1, as the app runs it), the tuning the app derives
// for the mode, and the controls the screen pushes to the receiver when a run starts (app/atv/atv_ui.cpp pushControls). The receiver must leave
// "no signal" and lock on the default card and on the other pictures and conditions the screen offers.
#include "dect2/atv/atv_synth_follow.h"
#include "dect2/atv/atv_testkit.h"
#include "dect2/engine/engine.h"
#include "dect2/engine/engine_testkit.h"
#include <chrono>
#include <cstdio>
#include <thread>

using namespace dect2;
using namespace dect2::enginetest;
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: " __VA_ARGS__); printf("\n"); fails++; } } while (0)

// What the radio and the receiver get for a synthetic source whose system is `sys`: the app follows the test signal (atvRxForSynth), whatever
// modulation the receiver was saved with (savedMod is only what it was left on; the app overrides it).
struct Rx { int mod; bool fm, wide; int nbtv; };
static Rx rxFor(int sys, int savedMod) {
    (void)savedMod;
    SynthConfig sc; sc.modeOpt[0] = sys;
    const AtvSynthRx f = atvRxForSynth(sc);
    return {f.modulation(), f.fm, f.wide, f.nbtv};
}

static void run(Engine& e, const char* label, int sys, int col, int pic, double snr, double cfo, int savedMod = 0, int retuneSys = -1) {
    const Rx r = rxFor(sys, savedMod);
    DeviceInfo dev; dev.kind = DeviceInfo::Synthetic; dev.name = "synthetic";
    TuneSettings tune;
    const ModeTuning* mt = modeTuning(10);
    tune.bandwidthMhz = mt->bandwidthMhz; tune.sampleRate = mt->sampleRate; tune.basebandFilterHz = mt->basebandHz; tune.centerHz = 600e6;
    if (r.fm && !r.nbtv) { tune.bandwidthMhz = 18; tune.sampleRate = 20e6; tune.basebandFilterHz = 18e6; }
    else if (r.wide && !r.nbtv) { tune.bandwidthMhz = 14; tune.sampleRate = 20e6; tune.basebandFilterHz = 16e6; }
    tune.synth.mode = 10;                        // pace stays 1: real time
    tune.synth.snrDb = snr; tune.synth.cfoHz = cfo;
    tune.synth.modeOpt[0] = sys; tune.synth.modeOpt[1] = col; tune.synth.modeOpt[2] = pic;
    FileOptions fo;
    e.atv().setSilent(true);
    e.setStandard(10);
    CHECK(e.start(dev, tune, fo), "%s: engine started", label);
    AtvReceiver& rx = e.atv();                   // what pushControls sends on a new run
    rx.setDeinterlace(0); rx.setStandard(-1, -1); rx.setColour(true); rx.setComb3d(false); rx.setSaturation(1.f); rx.setHue(0.f);
    rx.setDetector(0); rx.setNoiseReduction(-1); rx.setShowSnow(false); rx.setSoundSystem(0); rx.setSoundGate(false); rx.setSoundPll(false);
    rx.setDualSound(0); rx.setNbtv(32, 12.5); rx.setModulation(r.mod);
    RxTelemetry t; uint64_t seq = 0; int state = 0;
    auto waitLock = [&](int secs) {
        state = 0;
        const auto w0 = std::chrono::steady_clock::now();
        while (std::chrono::steady_clock::now() - w0 < std::chrono::seconds(secs)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            if (e.latestRx(t, seq)) { seq = t.seq; state = t.standard == 9 ? t.atv.state : 0; if (state == 2) break; }
        }
    };
    waitLock(12);
    printf("%s: state %d, %s, carrier %.1f dBFS, dropped %llu\n", label, state, atvSummary(t.atv).c_str(), (double)t.atv.carrierDbfs, (unsigned long long)e.droppedSamples());
    CHECK(state == 2, "%s: stuck in state %d (0 is 'no signal')", label, state);
    if (state == 2 && retuneSys >= 0) {          // the test-signal options changed while running: what the toolbar does (engine.retune), the receiver must lock again
        const std::string before = t.atv.system;
        tune.synth.modeOpt[0] = retuneSys; tune.synth.modeOpt[2] = (pic + 1) % 3; tune.synth.snrDb = snr - 3;
        CHECK(e.retune(tune), "%s: retune accepted", label);
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        waitLock(12);
        printf("%s: after retune state %d, %s (was '%s')\n", label, state, atvSummary(t.atv).c_str(), before.c_str());
        CHECK(state == 2, "%s: no lock after retune (state %d)", label, state);
    }
    e.stop();
}

int main() {
    Engine e;
    run(e, "default card, PAL B/G, 30 dB", 0, 0, 0, 30, 0);
    run(e, "colour bars, PAL I", 2, 0, 1, 30, 0);
    run(e, "grey ramp, NTSC M, offset", 4, 0, 2, 35, 20000);
    run(e, "SECAM D/K, noisy", 3, 3, 0, 20, -30000);
    // the receiver must follow the test signal's system, whatever modulation it was left on
    run(e, "synth FM-ATV, receiver AM", 15, 0, 0, 30, 0, 0);
    run(e, "synth NBTV AM, receiver AM", 13, 0, 0, 40, 0, 0);
    run(e, "synth NBTV FM, receiver AM", 14, 0, 0, 40, 0, 0);
    run(e, "synth system E, receiver AM", 8, 0, 0, 30, 0, 0);
    run(e, "synth AM, receiver saved FM", 0, 0, 0, 30, 0, 1);
    run(e, "synth AM, receiver saved NBTV AM", 0, 0, 0, 30, 0, 2);
    run(e, "synth AM, receiver saved NBTV FM", 0, 0, 0, 30, 0, 3);
    run(e, "retune PAL B/G to NTSC M while running", 0, 0, 0, 30, 0, 0, 4);
    run(e, "retune PAL B/G to PAL I while running", 0, 0, 0, 30, 0, 0, 2);
    if (fails) { printf("%d check(s) failed\n", fails); return 1; }
    printf("OK\n");
    return 0;
}
