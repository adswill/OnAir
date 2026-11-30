// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors
#include "scan/hunt_vm.h"
#include <cstdio>
#include <cstring>
using namespace huntvm;
using S = dect2::fastscan::Handoff;
static int gFail = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); gFail++; } } while (0)
int main() {
    FoundBook b;
    b.seen(461.0375e6, "dmr", "BS voice sync", 100);
    b.seen(124.9e6, "am", "speech", 90);
    b.seen(462.5125e6, "", "carrier only", 50);
    b.seen(118.75e6, "am", "speech", 80);
    b.seen(461.0376e6, "dmr", "", 120);   // the same channel (within 4 kHz): one row, two hits
    CHECK(b.rows().size() == 4 && b.find(461.0375e6)->hits == 2 && b.find(461.0375e6)->proof == "BS voice sync");
    b.find(118.75e6)->locked = true;
    b.find(124.9e6)->star = true;
    const auto& v = b.rows();
    CHECK(count(v, Filter::All) == 4 && count(v, Filter::Proven) == 2 && count(v, Filter::Unknown) == 1 && count(v, Filter::LockedOut) == 1);
    // last heard: the star first, then newest first
    auto a = visible(v, Filter::All, Sort::LastHeard);
    CHECK(a.size() == 4 && v[a[0]].freqHz == 124.9e6 && v[a[1]].freqHz == 461.0375e6 && v[a[2]].freqHz == 118.75e6 && v[a[3]].freqHz == 462.5125e6);
    auto f = visible(v, Filter::All, Sort::Frequency);
    CHECK(v[f[1]].freqHz == 118.75e6 && v[f[3]].freqHz == 462.5125e6);   // the star stays on top, the rest by frequency
    auto h = visible(v, Filter::Proven, Sort::Hits);
    CHECK(h.size() == 2 && v[h[1]].freqHz == 461.0375e6);
    auto u = visible(v, Filter::Unknown, Sort::LastHeard);
    CHECK(u.size() == 1 && v[u[0]].freqHz == 462.5125e6);
    CHECK(visible(v, Filter::LockedOut, Sort::LastHeard).size() == 1);
    CHECK(lastText(0.5) == "now" && lastText(12) == "12 s" && lastText(130) == "2 min" && lastText(7300) == "2 h");
    b.seen(462.5125e6, "dmr", "sync", 130);   // an unknown channel proven later moves to Proven
    CHECK(count(b.rows(), Filter::Unknown) == 0 && count(b.rows(), Filter::Proven) == 3);

    // the Catch card from the hand-off states
    CHECK(catchCard(S::Sweeping, false, false, 0, 0, 1.5).kind == CatchKind::NoRadio);
    CHECK(catchCard(S::Idle, true, false, 0, 0, 1.5).kind == CatchKind::Idle);
    CatchCard c = catchCard(S::Sweeping, true, false, 0, 0, 1.5);
    CHECK(c.kind == CatchKind::Sweeping && !c.showSignal && !c.ringActive && std::strcmp(c.word, "Sweeping") == 0);
    CHECK(catchCard(S::Confirming, true, false, 0, 0, 1.5).kind == CatchKind::Sweeping);
    c = catchCard(S::Parked, true, false, 10, 0, 1.5);
    CHECK(c.kind == CatchKind::Caught && c.showSignal && c.ringActive && c.ringFrac == 1);
    c = catchCard(S::Parked, true, true, 10, 0, 1.5);
    CHECK(c.kind == CatchKind::Holding && c.ringFrac == 1);
    // the hang countdown: 1.5 s hang that ends at t = 11.5
    c = catchCard(S::Hang, true, false, 10.0, 11.5, 1.5);
    CHECK(c.kind == CatchKind::Holding && std::fabs(c.hangRemainSec - 1.5) < 1e-9 && std::fabs(c.ringFrac - 1) < 1e-9);
    c = catchCard(S::Hang, true, false, 10.75, 11.5, 1.5);
    CHECK(std::fabs(c.hangRemainSec - 0.75) < 1e-9 && std::fabs(c.ringFrac - 0.5) < 1e-9);
    c = catchCard(S::Hang, true, false, 12.0, 11.5, 1.5);
    CHECK(c.hangRemainSec == 0 && c.ringFrac == 0);
    c = catchCard(S::Hang, true, true, 12.0, 11.5, 1.5);   // Hold keeps the ring full
    CHECK(c.ringFrac == 1 && c.kind == CatchKind::Holding);
    CHECK(remainText(0.94) == "0.9" && mhzText(461.0375e6) == "461.0375");
    printf(gFail ? "FAILED\n" : "ok\n");
    return gFail ? 1 : 0;
}
