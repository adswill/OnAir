// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Analog TV colour on weak signals: the colour lock follows the burst averaged over a field, so colour stays on at 12 and 10 dB carrier-to-noise
// ratio (PAL and NTSC) without the colour killer switching on and off, the colour noise in a static picture is printed, and the colours of a
// clean signal stay at their hues.
#include "dect2/atv/atv_testkit.h"
#include "../common/jobs.h"
#include <atomic>
#include <cmath>
#include <cstdio>

using namespace dect2;
using namespace dect2::atvkit;
using testjobs::jprintf;
static std::atomic<int> fails{0};
#define CHECK(c, ...) do { if (!(c)) { jprintf("FAIL: " __VA_ARGS__); jprintf("\n"); fails++; } } while (0)

namespace {
struct Result { int reports = 0, on = 0, flips = 0; double secs = 0; double chromaSd = 0; double hueErrDeg = 0; };

// hue angle of the colour difference (B-Y, R-Y) of an RGB triple
double hueOf(const double c[3]) {
    const double y = 0.299 * c[0] + 0.587 * c[1] + 0.114 * c[2];
    return std::atan2(c[0] - y, c[2] - y) * 180 / M_PI;
}

Result measure(int sys, int colour, double cnr, double secs, double settle) {
    AtvFormat f; atvMakeFormat(sys, colour, f);
    AtvGenConfig c; c.sys = sys; c.colour = colour; c.cnrDb = cnr; c.rate = 10e6; c.sound = 4;
    Options o; o.keepFrames = true;
    Result r;
    uint64_t seq = 0;
    int last = -1;
    double lastT = 0;
    o.onTime = [&](AtvReceiver& rx, double t) {
        AtvTelemetry tel;
        if (!rx.telemetry(tel, seq)) return;
        seq = tel.seq;
        if (t < settle || tel.state != 2) return;
        const int on = tel.colour && !tel.colourKiller ? 1 : 0;
        r.reports++; r.on += on;
        if (last >= 0 && on != last) r.flips++;
        last = on; lastT = t;
    };
    const Run run1 = run(c, secs, o);
    r.secs = lastT > settle ? lastT - settle : 0;
    AtvCard card(f);
    if (run1.frames.size() > 4) {
        // colour noise: spread of the colour difference over the pixels of each bar (away from its edges), averaged over the last pictures
        double sum = 0; int n = 0;
        for (size_t k = run1.frames.size() - 4; k < run1.frames.size(); k++) {
            const AtvFrame& fr = *run1.frames[k];
            int x0, x1, y0, y1;
            card.barsArea(x0, x1, y0, y1);
            for (int i = 1; i < 7; i++) {
                const int a = x0 + (x1 - x0) * i / 8, b = x0 + (x1 - x0) * (i + 1) / 8;
                double su = 0, sv = 0, su2 = 0, sv2 = 0; int m = 0;
                for (int y = y0 + (y1 - y0) / 5; y < y1 - (y1 - y0) / 5; y++)
                    for (int x = a + (b - a) / 4; x < b - (b - a) / 4; x++) {
                        const uint8_t* p = &fr.rgba[((size_t)y * fr.width + (size_t)x) * 4];
                        const double Y = 0.299 * p[0] + 0.587 * p[1] + 0.114 * p[2];
                        const double u = (p[2] - Y) / 255.0, v = (p[0] - Y) / 255.0;
                        su += u; sv += v; su2 += u * u; sv2 += v * v; m++;
                    }
                if (m > 0) { sum += std::sqrt(std::max(0.0, su2 / m - (su / m) * (su / m)) + std::max(0.0, sv2 / m - (sv / m) * (sv / m))); n++; }
            }
        }
        r.chromaSd = n ? sum / n : 0;
        double bars[8][3];
        barColours(*run1.frames.back(), card, bars);
        double ref[8][3];
        // the reference: the card's own picture
        std::vector<uint8_t> rf;
        card.referenceFrame(0, 0, rf);
        AtvFrame rfr; rfr.width = run1.frames.back()->width; rfr.height = run1.frames.back()->height; rfr.rgba = rf;
        barColours(rfr, card, ref);
        double worst = 0;
        for (int i = 1; i < 7; i++) {                    // the coloured bars (not white and not black)
            double d = hueOf(bars[i]) - hueOf(ref[i]);
            while (d > 180) d -= 360;
            while (d < -180) d += 360;
            worst = std::max(worst, std::fabs(d));
        }
        r.hueErrDeg = worst;
    }
    return r;
}
}

int main() {
    struct Sys { int sys, colour; const char* name; };
    const Sys systems[] = {{kAtvG, kAtvPal, "PAL B/G"}, {kAtvM, kAtvNtsc, "NTSC M"}};
    testjobs::Jobs jobs;
    for (const Sys& s : systems) {
        for (double cnr : {12.0, 10.0}) jobs.add([=] {
            const Result r = measure(s.sys, s.colour, cnr, 9.0, 3.0);
            const double frac = r.reports ? (double)r.on / r.reports : 0;
            jprintf("%-8s C/N %2.0f dB: colour on %.0f%% of %d reports, %d changes in %.1f s, chroma noise %.4f\n", s.name, cnr, 100 * frac, r.reports, r.flips, r.secs, r.chromaSd);
            CHECK(r.reports >= 20, "%s C/N %.0f: only %d reports", s.name, cnr, r.reports);
            CHECK(frac >= 0.95, "%s C/N %.0f: colour on in %.0f%% of the reports", s.name, cnr, 100 * frac);
            if (cnr == 12.0) CHECK(r.flips <= 1, "%s: the colour switched %d times in %.1f s", s.name, r.flips, r.secs);
        });
        jobs.add([=] {
            const Result r = measure(s.sys, s.colour, 40.0, 5.0, 3.0);
            jprintf("%-8s clean: worst hue error %.1f deg, chroma noise %.4f\n", s.name, r.hueErrDeg, r.chromaSd);
            CHECK(r.hueErrDeg < 12.0, "%s: hue error %.1f deg on the clean signal", s.name, r.hueErrDeg);
        });
    }
    jobs.run();
    if (fails) { jprintf("%d check(s) failed\n", fails.load()); return 1; }
    jprintf("OK\n");
    return 0;
}
