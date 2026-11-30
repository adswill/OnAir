// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Analog TV receiver on weak signals: PAL, NTSC and SECAM test cards at carrier-to-noise ratios down to 5 dB. The line sync is found by folding the
// signal at the line period (a matched filter over hundreds of lines) and followed by matched filters at the slots the loop expects, the picture
// is cleaned by the temporal filter. The picture must lock, have the right raster and stay close to the card (mean luminance difference, 0..255);
// noise alone must not lock. Before this the lock was lost below about 12 dB, and the picture was noise from 16 dB down (luma difference 40 and more).
#include "dect2/atv/atv_testkit.h"
#include "dect2/common/stable_random.h"
#include "../common/jobs.h"
#include "../common/test_long.h"
#include <atomic>
#include <cmath>
#include <cstdio>
#include <random>

using namespace dect2;
using namespace dect2::atvkit;
using testjobs::jprintf;
static std::atomic<int> fails{0};
#define CHECK(c, ...) do { if (!(c)) { jprintf("FAIL: " __VA_ARGS__); jprintf("\n"); fails++; } } while (0)

// PSNR (dB) of the luminance against the card over the bars, ramp and staircase, at the shift that fits best; and the streak metric: the spread of
// the row means over the flat bars (each bar is the same on every row), in grey levels
static double psnrLuma(const AtvFrame& f, const AtvCard& card, int dx, int dy) {
    std::vector<uint8_t> ref;
    card.referenceFrame(0, 0, ref);
    const int W = f.width, H = f.height;
    auto Y = [&](const uint8_t* q) { return 0.299 * q[0] + 0.587 * q[1] + 0.114 * q[2]; };
    double s = 0; long n = 0;
    for (int y = (int)(0.07 * H); y < (int)(0.47 * H); y += 2)
        for (int x = (int)(0.08 * W); x < (int)(0.92 * W); x += 2) {
            const int xx = x + dx, yy = y + dy;
            if (xx < 0 || xx >= W || yy < 0 || yy >= H) continue;
            const double d = Y(&f.rgba[((size_t)yy * W + (size_t)xx) * 4]) - Y(&ref[((size_t)y * W + (size_t)x) * 4]);
            s += d * d; n++;
        }
    return 10 * std::log10(255.0 * 255.0 / std::max(1e-9, s / std::max(1L, n)));
}
static double streakStd(const AtvFrame& f, const AtvCard& card) {
    int x0, x1, y0, y1;
    card.barsArea(x0, x1, y0, y1);
    double tot = 0; int nb = 0;
    for (int i = 0; i < 8; i++) {
        const int a = x0 + (x1 - x0) * i / 8, b = x0 + (x1 - x0) * (i + 1) / 8;
        const int xa = a + (b - a) / 4, xb = b - (b - a) / 4;
        std::vector<double> m;
        for (int y = y0 + (y1 - y0) / 5; y < y1 - (y1 - y0) / 5; y++) {
            double s = 0;
            for (int x = xa; x < xb; x++) { const uint8_t* q = &f.rgba[((size_t)y * f.width + (size_t)x) * 4]; s += 0.299 * q[0] + 0.587 * q[1] + 0.114 * q[2]; }
            m.push_back(s / std::max(1, xb - xa));
        }
        double mu = 0, v = 0;
        for (double d : m) mu += d;
        mu /= std::max<size_t>(1, m.size());
        for (double d : m) v += (d - mu) * (d - mu);
        tot += std::sqrt(v / std::max<size_t>(1, m.size())); nb++;
    }
    return tot / std::max(1, nb);
}

int main() {
    struct Sys { int sys, colour, lines; const char* name; };
    const Sys systems[] = {{kAtvG, kAtvPal, 625, "PAL B/G"}, {kAtvM, kAtvNtsc, 525, "NTSC M"}, {kAtvDK, kAtvSecam, 625, "SECAM D/K"}};
    // carrier-to-noise ratio (dB) and the largest luminance difference to the card that still counts as a picture
    struct Level { double cnr, maxLuma; };
    const Level levels[] = {{16, 28}, {12, 34}, {8, 54}, {5, 64}};
    testjobs::Jobs jobs;
    // the picture quality bench: PAL and NTSC at 25, 20, 15 and 12 dB (and clean): PSNR of the luminance and the streaks of the levels
    {
        struct Q { int sys, colour; const char* name; };
        const Q qs[] = {{kAtvG, kAtvPal, "PAL B/G"}, {kAtvM, kAtvNtsc, "NTSC M"}};
        const double cnrs[] = {40, 25, 20, 15, 12};
        for (const Q& q : qs) for (double cnr : cnrs) {
            if (!testLong() && cnr != 40 && cnr != 20 && cnr != 12) continue;
            jobs.add([=] {
                AtvFormat f; atvMakeFormat(q.sys, q.colour, f);
                AtvGenConfig c; c.sys = q.sys; c.colour = q.colour; c.cnrDb = cnr; c.rate = 10e6; c.sound = 4;
                const Run r = run(c, 7.0);
                if (!r.frame) { jprintf("%-8s C/N %2.0f dB: no picture\n", q.name, cnr); CHECK(false, "%s C/N %.0f: no picture", q.name, cnr); return; }
                const AtvCard card(f);
                int dx = 0, dy = 0;
                const double luma = lumaDifference(*r.frame, card, 3, &dx, &dy);
                const double ps = psnrLuma(*r.frame, card, dx, dy), st = streakStd(*r.frame, card);
                jprintf("BENCH %-8s C/N %2.0f dB: PSNR %.1f dB, luma difference %.1f, streaks %.2f\n", q.name, cnr, ps, luma, st);
                // what the picture must keep (limits from the measured results, with a margin)
                const double minPsnr = cnr >= 40 ? 21.5 : cnr >= 25 ? 21.0 : cnr >= 20 ? 20.0 : cnr >= 15 ? 17.0 : 15.0;
                const double maxStreak = cnr >= 40 ? 2.5 : cnr >= 25 ? 3.5 : cnr >= 20 ? 4.5 : cnr >= 15 ? 6.0 : 8.0;
                CHECK(ps > minPsnr, "%s C/N %.0f: PSNR %.1f dB (least %.0f)", q.name, cnr, ps, minPsnr);
                CHECK(st < maxStreak, "%s C/N %.0f: streaks %.2f (limit %.1f)", q.name, cnr, st, maxStreak);
            });
        }
    }
    // the default run: every system at the weakest level and PAL at the strongest too, and 3 s of noise; ONAIR_TEST_LONG=1 every level and 10 s of noise
    for (const Sys& s : systems) for (const Level& l : levels) {
        if (!testLong() && !(l.cnr == 5 || (s.sys == kAtvG && l.cnr == 16))) continue;
        jobs.add([=] {
        AtvFormat f; atvMakeFormat(s.sys, s.colour, f);
        AtvGenConfig c; c.sys = s.sys; c.colour = s.colour; c.cnrDb = l.cnr; c.rate = 10e6; c.sound = 4;
        c.cfoHz = 120e3;                                         // and a carrier that is not where the channel plan has it
        const Run r = run(c, 7.0);
        const double luma = r.frame ? lumaDifference(*r.frame, AtvCard(f), 3) : 999;
        jprintf("%-10s C/N %2.0f dB: state %d, %d lines, locked after %d ms, luma difference %.1f\n", s.name, l.cnr, r.tel.state, r.tel.lines, r.lockedAfterMs, luma);
        CHECK(r.tel.state == 2, "%s C/N %.0f: state %d", s.name, l.cnr, r.tel.state);
        CHECK(r.tel.lines == s.lines, "%s C/N %.0f: %d lines", s.name, l.cnr, r.tel.lines);
        CHECK(luma < l.maxLuma, "%s C/N %.0f: luminance difference %.1f (limit %.0f)", s.name, l.cnr, luma, l.maxLuma);
    }); }
    // noise alone, for a long time: no lock, no picture
    jobs.add([] {
        AtvReceiver rx;
        rx.setSilent(true);
        rx.configure(10e6);
        std::mt19937 rng(11);
        dect2::normal_distribution<float> g(0.f, 0.08f);
        std::vector<cf32> x(65536);
        uint64_t fs = 0;
        int frames = 0, locked = 0;
        const int chunks = testLongPick(48, 160);
        for (int k = 0; k < chunks; k++) {                       // about 1 s each 15 chunks: 3 s (10 s in the long run)
            for (auto& v : x) v = cf32{g(rng), g(rng)};
            rx.feed(x.data(), x.size());
            if (rx.frame(fs)) frames++;
            AtvTelemetry t;
            if (rx.telemetry(t, 0) && t.state == 2) locked++;
        }
        jprintf("noise only: %d pictures, %d reports locked\n", frames, locked);
        CHECK(frames == 0 && locked == 0, "noise gave %d pictures and %d locked reports", frames, locked);
    });
    jobs.run();
    if (fails) { jprintf("%d check(s) failed\n", fails.load()); return 1; }
    jprintf("OK\n");
    return 0;
}
