// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Scan lockouts (ageing schedule, proven hit, Perm and Timed) and the per-band noise guard (raise, recover, bands independent).
#include "dect2/scan/lockout.h"
#include <cmath>
#include <cstdio>
#include <limits>

using namespace dect2::scan;

static int gFail = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); gFail++; } } while (0)

static void AgingSchedule() {
    LockoutBook b;
    const int64_t f = 145500000;
    double t = 0;
    CHECK(!b.reportOpen(f, false, t));
    CHECK(!b.reportOpen(f, false, t));
    CHECK(!b.isLocked(f, t));
    CHECK(b.reportOpen(f, false, t));   // third empty in a row
    CHECK(b.isLocked(f, t));
    CHECK(b.kind(f, t) == LockKind::Auto);
    const double steps[] = {3, 6, 12, 30, 60, 120, 300, 300};
    for (int i = 0; i < 8; i++) {
        CHECK(std::fabs(b.nextRecheck(f, t) - (t + steps[i])) < 1e-9);
        CHECK(b.isLocked(f, t + steps[i] - 0.01));
        t += steps[i];
        CHECK(!b.isLocked(f, t));        // recheck due
        b.reportOpen(f, false, t);       // still empty: locked again, one step longer
    }
}

static void ProvenHitResets() {
    LockoutBook b;
    const int64_t f = 162550000;
    for (int i = 0; i < 3; i++) b.reportOpen(f, false, 0);
    CHECK(b.isLocked(f, 1));
    b.reportOpen(f, true, 3);
    CHECK(!b.isLocked(f, 3.5));
    CHECK(b.record(f)->emptyOpens == 0 && b.record(f)->provenHits == 1);
    b.reportOpen(f, false, 10); b.reportOpen(f, false, 10);
    CHECK(!b.isLocked(f, 10));           // count restarted
    b.reportOpen(f, false, 10);
    CHECK(std::fabs(b.nextRecheck(f, 10) - 13.0) < 1e-9);   // schedule restarted at 3 s
}

static void PermAndTimed() {
    LockoutBook b;
    b.lockPerm(100);
    CHECK(b.isLocked(100, 1e9) && b.kind(100, 0) == LockKind::Perm);
    CHECK(std::isinf(b.nextRecheck(100, 5)));
    b.reportOpen(100, true, 5);          // a proven hit does not lift a user lock
    CHECK(b.isLocked(100, 6));
    b.unlock(100);
    CHECK(!b.isLocked(100, 6));
    b.lockTimed(200, 10, 60);
    CHECK(b.isLocked(200, 69) && !b.isLocked(200, 70));
    CHECK(b.kind(200, 20) == LockKind::Timed && b.nextRecheck(200, 20) == 70);
    CHECK(b.nextRecheck(200, 80) < 0);
}

static void GuardRaisesThreshold() {
    NoiseGuard g(12.0);
    for (int t = 0; t < 60; t++) g.update(0, -90.0, t);
    CHECK(g.raiseDb(0) < 0.01);
    g.update(0, -84.0, 61);
    CHECK(std::fabs(g.raiseDb(0) - 6.0) < 1e-9);
    CHECK(std::fabs(g.threshold(0, -80.0) - (-74.0)) < 1e-9);
    g.update(0, -60.0, 62);
    CHECK(std::fabs(g.raiseDb(0) - 12.0) < 1e-9);   // capped
}

static void GuardRecovers() {
    NoiseGuard g(12.0);
    for (int t = 0; t < 30; t++) g.update(0, -90.0, t);
    g.update(0, -82.0, 30);
    CHECK(g.raiseDb(0) > 7.9);
    g.update(0, -88.0, 31);
    CHECK(std::fabs(g.raiseDb(0) - 2.0) < 1e-9);
    g.update(0, -90.0, 32);
    CHECK(g.raiseDb(0) < 0.01);
}

static void GuardPerBand() {
    NoiseGuard g;
    for (int t = 0; t < 20; t++) { g.update(1, -95.0, t); g.update(2, -95.0, t); }
    g.update(1, -85.0, 20);
    g.update(2, -95.0, 20);
    CHECK(g.raiseDb(1) > 9.9);
    CHECK(g.raiseDb(2) < 0.01);
    CHECK(g.raiseDb(7) == 0.0);          // unknown band
}

// #772: the user locks the exact peak a hold showed; the sweep looks at its raster cell, a few kHz away
static void LockNearPeak() {
    LockoutBook b;
    b.lockPerm(123456789);
    CHECK(!b.isLocked(123450000, 0));
    CHECK(b.isLockedNear(123450000, 12500, 0));
    CHECK(b.isLockedNear(123462500, 12500, 0));   // 5.7 kHz away: inside half a 25 kHz channel
    CHECK(!b.isLockedNear(123475000, 12500, 0));  // 18.2 kHz away: the next cell
    CHECK(!b.isLockedNear(123500000, 12500, 0));
    b.unlock(123456789);
    CHECK(!b.isLockedNear(123450000, 12500, 0));
}

int main() {
    LockNearPeak();
    AgingSchedule(); ProvenHitResets(); PermAndTimed();
    GuardRaisesThreshold(); GuardRecovers(); GuardPerBand();
    if (gFail) { printf("%d failures\n", gFail); return 1; }
    printf("scan_lockout OK\n");
    return 0;
}
