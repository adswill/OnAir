// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// LR-FHSS impairments: overlapping packets, carrier offset sweep (including every part of a 488 Hz bin and the 244 Hz polarity flip),
// transmitter clock error, off-centre channels and a receiver signal offset, and the SNR at which each setting still decodes.
#include "lrfhss_testkit.h"
#include <cstdio>
using namespace dect2;
#include "../common/test_util.h"

static lt::Tx make(int ocw, int cr, int seq, unsigned seed, double start, double cfo, int headers = 3, int grid = 0) {
    lt::Tx t;
    t.p.cr = cr; t.p.ocwKhz = ocw; t.p.seqId = seq; t.p.headers = headers; t.p.grid = grid;
    t.phy = lt::frame(10, 0x26010000u + seed, (uint16_t)(seed * 3), 9, seed);
    t.startSec = start; t.cfoHz = cfo;
    return t;
}

int main() {
    // overlapping packets at different carriers and times
    {
        lt::Tx a = make(137, 0, 21, 1, 0.3, 25000), b = make(137, 0, 99, 2, 0.75, -30000), c = make(137, 1, 150, 3, 1.1, 5000);
        const lt::Result r = lt::run(500000, {a, b, c}, 22, 5);
        const bool oa = lt::has(r, a.phy), ob = lt::has(r, b.phy), oc = lt::has(r, c.phy);
        printf("overlap: a %d b %d c %d (rows %zu)\n", oa, ob, oc, r.rows.size());
        CHECK(oa && ob, "two overlapping packets decode (a %d b %d)", oa, ob);
        CHECK(oa + ob + oc >= 2, "overlap of three: %d of 3", oa + ob + oc);
    }
    // carrier offset, within a bin (every 61 Hz) and far; the 244 Hz steps are the polarity flips
    {
        const double offs[] = {0, 61, 122, 183, 244, 305, 366, 427, 488, -61, -122, -183, -244, -305, -366, -427, -488, 3000.4, -12345.6, 40000, -40000, 70123, -90210};
        int bad = 0;
        for (size_t i = 0; i < sizeof offs / sizeof offs[0]; i++) {
            lt::Tx t = make(137, i % 4, 30 + (int)i, 200 + (unsigned)i, 0.3, offs[i], 2 + (int)(i % 3));
            const lt::Result r = lt::run(500000, {t}, 22, 300 + (unsigned)i);
            const bool ok = lt::has(r, t.phy);
            printf("offset %9.1f Hz cr %zu: %s\n", offs[i], i % 4, ok ? "ok" : "FAIL");
            if (!ok) bad++;
            CHECK(ok, "carrier offset %.1f Hz decodes", offs[i]);
        }
        (void)bad;
    }
    // transmitter symbol clock error
    {
        const double ppms[] = {-100, -40, -20, 0, 20, 40, 100};
        for (size_t i = 0; i < sizeof ppms / sizeof ppms[0]; i++) {
            lt::Tx t = make(137, 0, 11 + (int)i, 400 + (unsigned)i, 0.3, 1500);
            t.ppm = ppms[i];
            const lt::Result r = lt::run(500000, {t}, 22, 500 + (unsigned)i);
            const bool ok = lt::has(r, t.phy);
            printf("clock %6.0f ppm: %s\n", ppms[i], ok ? "ok" : "FAIL");
            CHECK(ok, "clock error %.0f ppm decodes", ppms[i]);
        }
    }
    // off-centre channel, and the receiver's own signal offset (the radio tuned away from the channel)
    {
        lt::Tx a = make(137, 0, 40, 600, 0.3, 150000), b = make(336, 1, 41, 601, 0.3, -90000), c = make(137, 0, 42, 602, 0.3, 80000);
        CHECK(lt::has(lt::run(500000, {a}, 22, 610), a.phy), "137 kHz channel 150 kHz off-centre");
        CHECK(lt::has(lt::run(500000, {b}, 22, 611), b.phy), "336 kHz channel 90 kHz off-centre");
        CHECK(lt::has(lt::run(500000, {c}, 22, 612, 80000), c.phy), "receiver signal offset +80 kHz on a channel at +80 kHz");
        lt::Tx d = make(1523, 0, 43, 603, 0.3, -100000);
        CHECK(lt::has(lt::run(2000000, {d}, 22, 613), d.phy), "1523 kHz channel 100 kHz off-centre at 2 Msps");
        lt::Tx e = make(1523, 1, 44, 604, 0.3, 0, 2, 1);
        CHECK(lt::has(lt::run(2000000, {e}, 22, 614), e.phy), "1523 kHz channel, 25 kHz grid, 2 header replicas");
    }
    // the decode threshold: SNR in 488 Hz, 3 trials per level, lowest level where all or most decode
    {
        struct Case { const char* name; int ocw; double fs; int cr; };
        const Case cases[] = {{"137 kHz CR 1/3", 137, 500000, 0}, {"137 kHz CR 5/6", 137, 500000, 3}, {"336 kHz CR 2/3", 336, 500000, 1}, {"1523 kHz CR 1/3 (2 Msps)", 1523, 2000000, 0}};
        for (const Case& cs : cases) {
            int thrAll = 99, thrMost = 99;
            printf("threshold %s:", cs.name);
            for (int snr = 16; snr >= -2; snr -= 2) {
                int okn = 0;
                for (int tr = 0; tr < 3; tr++) {
                    lt::Tx t = make(cs.ocw, cs.cr, 7 + tr * 61 + snr * 3 + 40, 700 + (unsigned)(tr + snr * 5 + 50), 0.3 + 0.0137 * tr, 700.0 * tr - 600, 2 + tr % 3);
                    if (lt::has(lt::run(cs.fs, {t}, snr, 800 + (unsigned)(snr + 5) * 7 + (unsigned)tr), t.phy)) okn++;
                }
                printf(" %d:%d/3", snr, okn);
                if (okn == 3) thrAll = snr;
                if (okn >= 2) thrMost = snr;
                if (snr >= 12) CHECK(okn == 3, "%s: %d dB decodes %d of 3", cs.name, snr, okn);
            }
            printf("   (all 3 down to %d dB, 2 of 3 down to %d dB)\n", thrAll, thrMost);
        }
    }
    return testSummary("lrfhss_impair");
}
