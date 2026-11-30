// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The analogue TV sound detectors run only on the systems that can carry them: BTSC never on PAL B/G, D/K or I (counted in the receiver),
// and still on NTSC-M, where the picture must lock as before. Simulated signals only.
#include "dect2/atv/atv_gen.h"
#include "dect2/atv/atv_rx.h"
#include "dect2/atv/atv_std.h"
#include <cstdio>
#include <string>
#include <vector>
using namespace dect2;
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: " __VA_ARGS__); printf("\n"); fails++; } } while (0)

struct Run { uint64_t btsc = 0; int state = 0; std::string sound; };

// the whole receiver on a generated signal for `seconds`: how often BTSC ran, the picture state and the sound it reports
static Run runSystem(int sys, int colour, double seconds) {
    AtvGenConfig g;
    g.sys = sys; g.colour = colour; g.cnrDb = 40; g.rate = 10e6; g.sound = 0;
    AtvGenerator gen(g);
    AtvReceiver rx;
    rx.setSilent(true);
    rx.configure(g.rate);
    std::vector<cf32> buf(65536);
    AtvTelemetry t;
    uint64_t seq = 0;
    Run r;
    const size_t total = (size_t)(seconds * g.rate);
    for (size_t done = 0; done < total; done += buf.size()) {
        gen.generate(buf.data(), buf.size());
        rx.feed(buf.data(), buf.size());
        if (rx.telemetry(t, seq)) { seq = t.seq; r.state = t.state; r.sound = t.soundSystem; }
    }
    r.btsc = rx.btscRuns();
    return r;
}

int main() {
    // PAL: the sound carriers are at 5.5 MHz (B/G), 6.0 MHz (I) and 6.5 MHz (D/K); BTSC is never looked for there
    struct Pal { const char* name; int sys; };
    for (const Pal p : {Pal{"PAL B/G", kAtvG}, Pal{"PAL I", kAtvI}, Pal{"PAL D/K", kAtvDK}}) {
        const Run r = runSystem(p.sys, kAtvPal, 5.0);
        printf("%-8s state %d sound '%s' BTSC runs %llu\n", p.name, r.state, r.sound.c_str(), (unsigned long long)r.btsc);
        CHECK(r.state == 2, "%s: picture not locked (state %d)", p.name, r.state);
        CHECK(r.btsc == 0, "%s: BTSC ran %llu blocks on a PAL signal", p.name, (unsigned long long)r.btsc);
    }

    // NTSC-M: the 4.5 MHz sound is still looked at for BTSC, and the picture locks
    {
        const Run r = runSystem(kAtvM, kAtvNtsc, 5.0);
        printf("NTSC-M   state %d sound '%s' BTSC runs %llu\n", r.state, r.sound.c_str(), (unsigned long long)r.btsc);
        CHECK(r.state == 2, "NTSC-M: picture not locked (state %d)", r.state);
        CHECK(r.btsc > 0, "NTSC-M: BTSC did not run");
    }
    printf(fails ? "sound gate FAILED\n" : "sound gate passed\n");
    return fails ? 1 : 0;
}
