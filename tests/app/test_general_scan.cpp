// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The General screen's Scan bar logic (app/general/general_scan.h): step order, lockout skip, squelch stop and the resume delay, the priority check
// every N seconds, the band bounds, and which memories stay in the same demodulator.
#include "../../app/general/general_scan.h"
#include <cmath>
#include <cstdio>

using namespace genscan;

static int gFail = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); gFail++; } } while (0)

static Mem M(double mhz, bool lock = false, bool prio = false) { Mem m; m.mhz = mhz; m.mode = "nfm"; m.lockout = lock; m.priority = prio; return m; }
static bool same(double a, double b) { return std::fabs(a - b) < 1e-6; }

// Runs the scan with the squelch closed for `secs` seconds (0.1 s frames); returns the frequency of each new channel in order.
static std::vector<double> run(Scan& s, double& now, double secs, bool squelch = false) {
    std::vector<double> v;
    const double end = now + secs;
    while (now < end) { now += 0.1; if (s.tick(now, true, squelch)) v.push_back(s.target().mhz); }
    return v;
}

int main() {
    Settings st; st.dwellSec = 1; st.resumeSec = 3; st.priorityOn = false;

    {   // step order: table order, wrapping
        Scan s; double now = 0;
        CHECK(s.startMemories({M(100), M(101), M(102)}, st, now));
        CHECK(same(s.target().mhz, 100));
        const auto v = run(s, now, 6);
        CHECK(v.size() >= 3 && same(v[0], 101) && same(v[1], 102) && same(v[2], 100));
    }
    {   // lockout skip: a memory already locked is never visited; a lockout during the scan removes the channel from every later round
        Scan s; double now = 0;
        CHECK(s.startMemories({M(100), M(101, true), M(102)}, st, now));
        const auto a = run(s, now, 8);
        for (double f : a) CHECK(!same(f, 101));
        Scan t; now = 0;
        CHECK(t.startMemories({M(100), M(101), M(102)}, st, now));
        const auto b = run(t, now, 1.6);
        CHECK(!b.empty() && same(t.target().mhz, 101));
        CHECK(t.lockout(now));
        CHECK(same(t.target().mhz, 102));
        CHECK(t.lockedMhz.size() == 1 && same(t.lockedMhz[0], 101));
        const auto c = run(t, now, 10);
        CHECK(c.size() >= 4);
        for (double f : c) CHECK(!same(f, 101));
        // lock everything out: the scan ends
        CHECK(t.lockout(now) || !t.running());
        while (t.running()) { if (!t.lockout(now)) break; }
        CHECK(!t.running());
    }
    {   // squelch stop, then the resume delay
        Scan s; double now = 0;
        CHECK(s.startMemories({M(100), M(101)}, st, now));
        run(s, now, 0.5);                                       // settling, quiet
        CHECK(s.m.state() == scanlist::Machine::Dwell);
        const auto open = run(s, now, 5, true);                 // the squelch opens on 100: it holds there
        CHECK(open.empty() && same(s.target().mhz, 100));
        CHECK(s.m.state() == scanlist::Machine::Hold);
        CHECK(s.m.hitStarted());
        const double closedAt = now;
        const auto c1 = run(s, now, 2.5);                       // closed for less than the resume delay: still there
        CHECK(c1.empty() && same(s.target().mhz, 100));
        CHECK(s.m.state() == scanlist::Machine::Hang);
        const auto c2 = run(s, now, 1.0);                       // past the delay: moves on
        CHECK(c2.size() == 1 && same(c2[0], 101));
        CHECK(now - closedAt >= st.resumeSec - 0.2);
    }
    {   // priority check every N seconds (and off when off)
        Settings p = st; p.priorityOn = true; p.prioritySec = 5; p.dwellSec = 1;
        Scan s; double now = 0;
        CHECK(s.startMemories({M(100), M(101), M(110, false, true), M(102)}, p, now));
        double firstPrio = -1, secondPrio = -1;
        while (now < 30) {
            now += 0.1;
            if (s.tick(now, true, false) && same(s.target().mhz, 110)) { if (firstPrio < 0) firstPrio = now; else if (secondPrio < 0) secondPrio = now; }
        }
        CHECK(firstPrio >= 5 - 0.2 && firstPrio < 8);
        CHECK(secondPrio - firstPrio >= 5 - 0.2 && secondPrio - firstPrio < 9);
        Scan o; now = 0;
        CHECK(o.startMemories({M(100), M(101), M(110, false, true)}, st, now));   // priorityOn false: 110 is not given the schedule
        CHECK(o.m.prioritySec == 0);                                // 110 is an ordinary row: visited once per round like the others
        int n110 = 0, n101 = 0;
        while (now < 30) { now += 0.1; if (o.tick(now, true, false)) { n110 += same(o.target().mhz, 110); n101 += same(o.target().mhz, 101); } }
        CHECK(std::abs(n110 - n101) <= 1);
    }
    {   // band bounds
        const BandRange b = bandRange(118e6, 137e6, 25);
        CHECK(b.ok && same(b.loMhz, 118) && same(b.hiMhz, 137));
        CHECK(!bandRange(137e6, 118e6, 25).ok && !bandRange(0, 10e6, 25).ok);
        const BandRange big = bandRange(1e6, 1000e6, 0.001);        // a runaway range is cut
        CHECK(big.ok && (big.hiMhz - big.loMhz) * 1000 / big.stepKhz <= (double)kMaxBandSteps);
        Scan s; double now = 0;
        Settings q = st; q.dwellSec = 0.2;
        const BandRange nb = bandRange(145.000e6, 145.100e6, 25);   // 5 steps
        CHECK(s.startBand(nb, "nfm", q, now) && same(s.target().mhz, 145.000));
        double lo = 1e9, hi = 0; int n = 0;
        while (now < 12) { now += 0.1; if (s.tick(now, true, false)) { lo = std::min(lo, s.target().mhz); hi = std::max(hi, s.target().mhz); n++; } }
        CHECK(n > 5 && lo >= 145.000 - 1e-9 && hi <= 145.100 + 1e-9 && same(hi, 145.100));
        CHECK(!s.startBand(BandRange{}, "nfm", q, now));
        // lock a band step out
        Scan t; now = 0;
        CHECK(t.startBand(nb, "nfm", q, now));
        CHECK(t.lockout(now) && same(t.target().mhz, 145.025));
        for (double f : run(t, now, 12)) CHECK(!same(f, 145.000));
    }
    {   // a hand move of the dial stops the scan: more than half a 25 kHz step away; a half step or the same value does not
        CHECK(!movedByHand(145.000, 145.000, 25));
        CHECK(!movedByHand(145.000, 145.0125, 25));          // exactly half a step
        CHECK(movedByHand(145.000, 145.0375, 25));           // 1.5 steps
        CHECK(movedByHand(145.000, 144.9625, 25));           // 1.5 steps down
        CHECK(!movedByHand(145.000, 145.0075, 25));          // 0.3 step
    }
    {   // the same demodulator or the other scanner
        std::vector<Mem> all = {M(100), M(101)}; all[1].mode = "am";
        CHECK(needsOtherMode(all, "nfm") && sameMode(all, "nfm").size() == 1);
        all.pop_back();
        CHECK(!needsOtherMode(all, "nfm"));
    }
    if (!gFail) printf("general_scan: all passed\n");
    return gFail ? 1 : 0;
}
