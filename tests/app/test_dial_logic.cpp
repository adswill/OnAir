// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The analogue dial's value -> angle mapping and the needle ballistics (app/ui/kit/dial_logic.h).
#include "../../app/ui/kit/dial_logic.h"
#include <cmath>
#include <cstdio>
using namespace dial;
static int fails = 0;
static void check(bool ok, const char* w) { if (!ok) { printf("FAIL: %s\n", w); fails++; } }
static bool near(float a, float b, float e = 1e-4f) { return std::fabs(a - b) <= e; }
int main() {
    // linear scale: ends, middle, clamping, nan, degenerate range
    check(near(fraction(-60, -60, 0), 0) && near(fraction(0, -60, 0), 1) && near(fraction(-30, -60, 0), 0.5f), "linear ends and middle");
    check(fraction(-99, -60, 0) == 0 && fraction(20, -60, 0) == 1, "linear clamps");
    check(fraction(NAN, 0, 1) == 0 && fraction(5, 1, 1) == 0 && fraction(5, 2, 1) == 0, "nan and empty range give 0");
    // log scale: equal ratios are equal steps; at or below lo is 0
    check(near(fraction(10, 1, 100, true), 0.5f) && near(fraction(1, 1, 100, true), 0) && near(fraction(100, 1, 100, true), 1), "log decades");
    check(fraction(0.5f, 1, 100, true) == 0 && fraction(0, 1, 100, true) == 0 && fraction(1e6f, 1, 100, true) == 1, "log clamps, zero is safe");
    check(near(fraction(0.5f, 0, 1, true), 0.5f), "log with lo <= 0 falls back to linear");
    // angle: a 270 degree sweep, clamped
    check(near(angle(0), kArcStart) && near(angle(1), kArcEnd) && near(angle(0.5f), 1.5f * kPi), "angle ends and middle");
    check(near(angle(-3), kArcStart) && near(angle(7), kArcEnd), "angle clamps");
    check(near(kArcEnd - kArcStart, 1.5f * kPi), "270 degree sweep");

    // step response to full scale at 60 fps
    Needle n; n.step(0.f, 0.016f);
    float t = 0, rise = -1, maxv = 0;
    for (int i = 0; i < 600; i++) {
        n.step(1.f, 1.f / 60); t += 1.f / 60;
        if (rise < 0 && n.pos >= 0.9f) rise = t;
        maxv = std::max(maxv, n.pos);
        check(n.pos >= 0 && n.pos <= Needle::kMaxOvershoot + 1e-4f, "stays inside the case");
    }
    check(rise > 0.05f && rise < 0.3f, "rise time to 90% is quick");
    check(maxv > 1.0f && maxv <= 1.12f, "a little overshoot, bounded");
    check(near(n.pos, 1.f, 0.005f) && std::fabs(n.vel) < 0.01f, "settles on the value");
    check(n.shown() <= 1.f, "drawn needle never beyond full scale");

    // decay is slower than attack, and does not swing below the value
    Needle d; d.step(1.f, 0.016f);
    float t90 = 0, minv = 1;
    for (int i = 0; i < 1200; i++) {
        d.step(0.f, 1.f / 60); t90 += 1.f / 60; minv = std::min(minv, d.pos);
        if (d.pos <= 0.1f) break;
    }
    check(t90 > 2 * rise, "falling takes more than twice as long as rising");
    check(minv >= 0.f && d.pos < 0.11f, "decays to the floor without going below");

    // the same result at 30 fps and 144 fps (no frame-rate dependence beyond a small error)
    Needle a, b; a.step(0, 0.01f); b.step(0, 0.01f);
    for (int i = 0; i < 30; i++) a.step(1.f, 1.f / 30);
    for (int i = 0; i < 144; i++) b.step(1.f, 1.f / 144);
    check(near(a.pos, b.pos, 0.02f), "frame-rate independent after 1 s");

    // the first frame lands on the value; a huge dt is capped (a stalled UI does not fling the needle)
    Needle f; f.step(0.7f, 0.016f);
    check(near(f.pos, 0.7f) && near(f.peak, 0.7f), "first frame lands on the value");
    f.step(1.f, 100.f);
    check(f.pos <= Needle::kMaxOvershoot, "huge dt is capped");

    // peak hold: jumps with the needle, holds 1.5 s, then sinks slower than the needle falls
    Needle p; p.step(0, 0.016f);
    for (int i = 0; i < 120; i++) p.step(0.8f, 1.f / 60);
    const float top = p.peak;
    check(top >= 0.79f, "peak follows the rise");
    for (int i = 0; i < 120; i++) p.step(0.f, 1.f / 60);   // 2 s of falling: the hold ends at 1.5 s
    check(p.peak > p.pos && p.peak <= top, "peak is held above the falling needle");
    for (int i = 0; i < 60 * 8; i++) p.step(0.f, 1.f / 60);
    check(p.peak < 0.05f, "peak sinks to the floor in the end");
    Needle q; q.step(0, 0.016f);
    for (int i = 0; i < 18; i++) q.step(0.8f, 1.f / 60);
    const float q0 = q.peak;
    for (int i = 0; i < 60; i++) q.step(0.f, 1.f / 60);   // 1 s: still inside the 1.5 s hold
    check(near(q.peak, q0), "peak does not move during the hold");

    check(near(Needle().pos, 0) && !Needle().primed, "default state");
    if (fails) { printf("%d failed\n", fails); return 1; }
    printf("OK\n");
    return 0;
}
