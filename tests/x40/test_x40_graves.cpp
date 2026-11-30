// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// GRAVES carrier and meteor echoes: carrier offset and drift, echo Doppler and strength, noise; noise alone and a carrier alone give no echo.
#include "x40_gen.h"
#include "dect2/x40/graves_hours.h"
using namespace x40gen; using namespace dect2;
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

// Noise power per input sample so that a tone of amplitude amp stands snrBinDb above the mean noise in its FFT bin: the receiver filters to about 2.2 kHz
// (noise fraction 2202 / fs) and the Blackman-Harris window has (sum w)^2 / sum w^2 = 510.
static double noisePower(double fs, double amp, double snrBinDb) { return amp * amp * 510.0 / std::pow(10.0, snrBinDb / 10) * fs / 2202.0; }

int main() {
    const double fs = 250000;
    // echoes of different Doppler and strength; carrier off-centre and drifting; the carrier is much stronger than the echoes
    for (double carrier : {0.0, 150.0, -380.0}) for (double dop : {-700.0, -90.0, 60.0, 420.0}) for (double amp : {0.05, 0.02}) {
        std::vector<Echo> e = {{6.0, 1.5, dop, amp}, {14.0, 2.5, dop * 0.5 + 30, amp}};
        auto x = graves(fs, 22.0, carrier, 1.0, e);
        addNoise(x, noisePower(fs, 0.02, 20), 21);   // the weaker echoes stand 20 dB over the noise in a bin
        auto t = run(x40::Graves, x, fs);
        int got = countKind(t, "Meteor echo");
        CHECK(got == 2, "carrier %.0f dop %.0f amp %.2f: %d echoes", carrier, dop, amp, got);
        CHECK(std::fabs(t.cfoHz - carrier) < 4.0, "carrier %.1f measured %.1f", carrier, t.cfoHz);
        // the first echo's Doppler (rows are newest first)
        if (got == 2) { const double d = atof(t.rows.back().id.c_str()); CHECK(std::fabs(d - dop) < 12.0, "dop %.0f measured %.0f", dop, d); }
        // the Doppler-against-time plot: one point per echo, in time order
        if (got == 2) {
            // two plots since 4.9: the Doppler against time (first) and the echoes per hour over the last 24 h (second, added in 4.9 by a3f168dd0)
            CHECK(t.plots.size() == 2 && t.plots[0].series.size() == 1 && t.plots[1].series.size() == 1, "plot count %zu", t.plots.size());
            if (t.plots.size() == 2 && t.plots[0].series.size() == 1) {
                const auto& pts = t.plots[0].series[0].pts;
                CHECK(pts.size() == 2, "plot points %zu", pts.size());
                if (pts.size() == 2) {
                    CHECK(std::fabs(pts[0].second - dop) < 12.0, "plot dop %.0f measured %.0f", dop, pts[0].second);
                    CHECK(std::fabs(pts[1].second - (dop * 0.5 + 30)) < 12.0, "plot dop2 %.0f measured %.0f", dop * 0.5 + 30, pts[1].second);
                    CHECK(pts[0].first < pts[1].first, "plot times not in order");
                }
            }
        }
    }
    // sensitivity: count echoes found against echo strength over the noise (per 2.3 Hz bin), 10 echoes each
    for (double snr : {24.0, 20.0, 17.0, 14.0, 10.0}) {
        std::vector<Echo> e; for (int i = 0; i < 10; i++) e.push_back({5.0 + i * 5.0, 1.2, (i % 2 ? 1 : -1) * (100.0 + 30 * i), 0.02});
        auto x = graves(fs, 58.0, 40.0, 1.0, e); addNoise(x, noisePower(fs, 0.02, snr), 5);
        auto t = run(x40::Graves, x, fs);
        printf("echo %.0f dB over the noise in a bin: %d of 10 found, %d extra\n", snr, std::min(10, countKind(t, "Meteor echo")), std::max(0, countKind(t, "Meteor echo") - 10));
        if (snr >= 20) CHECK(countKind(t, "Meteor echo") == 10, "snr %.0f: %d of 10", snr, countKind(t, "Meteor echo"));
    }
    // false decodes: a carrier with noise only, 10 minutes of it
    {
        auto x = graves(fs, 600.0, 55.0, 1.0, {}); addNoise(x, noisePower(fs, 0.02, 14), 8);
        auto t = run(x40::Graves, x, fs); CHECK(countKind(t, "Meteor echo") == 0, "echoes from noise: %d", countKind(t, "Meteor echo"));
    }
    {
        std::vector<cf32> z((size_t)(fs * 120)); addNoise(z, 1.0, 4);
        auto t = run(x40::Graves, z, fs); CHECK(t.rows.empty(), "noise only: %zu rows", t.rows.size());
    }
    // echoes per hour: three echoes in hour 1 give that hour's count; the 24-hour window drops older hours
    {
        auto h = x40::echoesPerHour({3700, 3800, 5000}, 3900);   // now is 1 h 05 min: hours 0 and 1 are in the window
        CHECK(h.size() == 2 && h[0].first == 0 && h[0].second == 0 && h[1].first == 1 && h[1].second == 3, "one hour: %zu slots", h.size());
        auto old = x40::echoesPerHour({100, 90000}, 25 * 3600.0);   // hour 0 falls out of the last 24 h; 90000 s is hour 25 and counts
        CHECK(old.size() == 24 && old.front().first == 2 && old.back().first == 25 && old.back().second == 1, "window: %zu slots", old.size());
        double total = 0; for (auto& p : old) total += p.second;
        CHECK(total == 1, "window total %.0f (only the echo at 90000 s is in the window)", total);
    }
    printf(fails ? "x40 graves: %d FAILED\n" : "x40 graves: ok\n", fails);
    return fails ? 1 : 0;
}
