// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Users report that switching modes sometimes leaves the receiver running with nothing coming in until it is restarted, and that a
// second receiver does not work. This switches the main mode 200 times in a row (FM, DMR, HF digital, ADS-B) on the synthetic source,
// and after each switch requires that spectrum frames keep arriving with a growing sequence number, and that the receiver reports
// running. The dual-receive case switches the main mode beside a second one: the second is suspended (with a reason) while it is the same
// mode as the main or its frequency is outside the main's capture, and runs again as soon as the main's capture covers it.
#include "dect2/engine/engine.h"
#include "dect2/engine/mode_tuning.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <thread>
using namespace dect2;
#include "../common/test_util.h"

static bool framesFlow(Engine& e, uint64_t& seq, int minNew, int ms) {
    int got = 0;
    const auto t0 = std::chrono::steady_clock::now();
    SpectrumFrame f;
    while (got < minNew && std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(ms)) {
        if (e.latestSpectrum(f, seq)) { seq = f.seq; got++; }
        else std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return got >= minNew;
}

struct Target { const char* id; int stdMode; double rate; double bwMhz; double centreMhz; };

static bool switchTo(Engine& e, const Target& g, bool fm) {
    e.stop();   // what selectMode does first
    e.setStandard(g.stdMode);
    TuneSettings t;
    DeviceInfo dev; dev.kind = DeviceInfo::Synthetic; dev.name = "test signal";
    t.synth.mode = g.stdMode; t.sampleRate = g.rate; t.bandwidthMhz = g.bwMhz; t.centerHz = g.centreMhz * 1e6;
    FileOptions fo;
    (void)fm;
    return e.start(dev, t, fo) && e.running();
}

int main() {
    Engine e;
    const double kFmRate = 2e6;
    std::vector<Target> targets;
    targets.push_back({"fm", 7, kFmRate, 0.2, 100.0});
    for (const char* id : {"dmr", "hfdig", "adsb"}) {
        const ModeTuning* m = modeTuningById(id);
        CHECK(m, "mode %s has a tuning", id);
        if (m) targets.push_back({id, m->stdMode, m->sampleRate, m->bandwidthMhz, m->defMhz});
    }
    CHECK(targets.size() == 4, "all four modes have tunings");
    int failures = 0;
    uint64_t seq = 0;
    for (int i = 0; i < 200; i++) {
        const Target& g = targets[i % targets.size()];
        if (!switchTo(e, g, g.stdMode == 7)) { CHECK(false, "switch %d to %s: did not start", i, g.id); failures++; break; }
        seq = 0;   // a fresh receiver counts its frames from the start
        if (!framesFlow(e, seq, 3, 3000)) {
            CHECK(false, "switch %d to %s: spectrum frames stopped after the switch", i, g.id);
            failures++;
            break;
        }
    }
    e.stop();

    // dual receive: FM in the main receiver, DMR as the second mode; the main mode is switched and the second follows the rules below
    const ModeTuning* dmr = modeTuningById("dmr");
    if (dmr) {
        switchTo(e, targets[0], true);
        CHECK(e.setSecondary(dmr->stdMode, 0.2e6), "second mode accepted: %s", e.secondaryNote().c_str());
        CHECK(e.secondaryRunning(), "second mode runs beside FM: %s", e.secondaryNote().c_str());
        // The second mode is DMR at 100.2 MHz, so only a capture that covers that frequency (FM at 100 MHz) can carry it. Beside DMR as the
        // main it is the same mode: suspended, and the note says why. Back on FM it resumes by itself. HF digital and ADS-B captures are far
        // from 100.2 MHz: it stays suspended there, with a note.
        struct Step { int target; bool runs; const char* note; };
        const Step steps[] = {
            {1, false, "already the first mode"},   // DMR as the main: duplicate of the second
            {0, true, nullptr},                     // FM as the main: the capture covers 100.2 MHz again, the second resumes
            {2, false, "suspended"},                // HF digital: 14 MHz capture
            {3, false, "suspended"},                // ADS-B: 1090 MHz capture
        };
        for (int i = 0; i < 20 && failures == 0; i++) {
            for (const Step& st : steps) {
                const Target& g = targets[st.target];
                if (!switchTo(e, g, false)) { CHECK(false, "dual %d: main did not restart at %s", i, g.id); failures++; break; }
                seq = 0;
                if (!framesFlow(e, seq, 3, 3000)) { CHECK(false, "dual %d: frames stopped with %s as main", i, g.id); failures++; break; }
                CHECK(e.secondaryRunning() == st.runs, "dual %d: second mode %s after the main switched to %s: %s", i,
                      st.runs ? "not running" : "still running", g.id, e.secondaryNote().c_str());
                if (e.secondaryRunning() != st.runs) { failures++; break; }
                if (st.note && !std::strstr(e.secondaryNote().c_str(), st.note)) {
                    CHECK(false, "dual %d: suspended without the reason (%s) with %s as main: %s", i, st.note, g.id, e.secondaryNote().c_str());
                    failures++; break;
                }
            }
        }
        e.setSecondary(0, 0);
        e.stop();
    }
    CHECK(failures == 0, "%d failures", failures);
    return testSummary("engine_mode_switch_stall");
}
