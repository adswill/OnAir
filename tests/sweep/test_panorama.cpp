// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Panorama: a 10 MHz span from a 2.4 Msps fake radio, stitched from several steps, with tones whose place in the strip is checked.
#include "dect2/sweep/panorama.h"
#include "dect2/common/stable_random.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <random>
using namespace dect2;
using namespace dect2::sweep;

static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

class FakeRadio : public SweepSource {
public:
    double rate = 2.4e6;
    std::function<double(double)> gainDb;   // optional: the radio's gain (dB) at a centre frequency, a gain step between retunes
    std::vector<std::pair<double, double>> tones;   // Hz, amplitude
    bool retune(double hz, std::string&) override { fc_ = hz; return true; }
    size_t capture(cf32* out, size_t n) override {
        dect2::normal_distribution<float> g(0.f, 0.005f);
        for (size_t i = 0; i < n; i++, t_++) {
            float re = g(rng_), im = g(rng_);
            for (auto& tn : tones) {
                if (std::fabs(tn.first - fc_) > 0.45 * rate) continue;
                const double ph = 2 * M_PI * std::fmod((tn.first - fc_) * (double)t_ / rate, 1.0);
                re += (float)(tn.second * std::cos(ph)); im += (float)(tn.second * std::sin(ph));
            }
            out[i] = cf32(re, im);
        }
        if (gainDb) {
            const float a = (float)std::pow(10.0, gainDb(fc_) / 20.0);
            for (size_t i = 0; i < n; i++) out[i] *= a;
        }
        return n;
    }
    double sampleRate() const override { return rate; }
private:
    double fc_ = 0; uint64_t t_ = 0; std::mt19937 rng_{7};
};

int main() {
    // the config
    const SweepConfig c = panoramaConfig(100e6, 10e6);
    CHECK(std::fabs(c.startHz - 95e6) < 1 && std::fabs(c.stopHz - 105e6) < 1, "range %.0f..%.0f", c.startHz, c.stopHz);
    CHECK(std::fabs(c.cropFrac - 0.10) < 1e-9, "crop %.2f", c.cropFrac);
    CHECK(panoramaConfig(1e6, 20e6).startHz > 0, "start must stay above 0");
    const int steps = panoramaSteps(10e6, 2.4e6);
    CHECK(steps >= 5 && steps <= 8, "steps at 2.4 Msps: %d", steps);   // 10 MHz / (2.4 MHz * 0.8 kept) ~ 5.2 -> 6
    CHECK(panoramaSteps(10e6, 0) == 0, "no rate");
    CHECK(panoramaSteps(20e6, 2.4e6) > panoramaSteps(5e6, 2.4e6), "a wider span needs more steps");

    // the sweep: tones across the span, in different steps and near a step boundary
    FakeRadio r;
    r.tones = {{95.8e6, 0.1}, {99.2e6, 0.1}, {100.0e6, 0.1}, {103.7e6, 0.1}, {104.6e6, 0.1}};
    Sweep s; std::string err;
    CHECK(runSweep(r, c, s, err), "sweep: %s", err.c_str());
    CHECK(s.hops == steps, "hops %d vs %d", s.hops, steps);
    const double covered = s.bins() * s.binHz;
    CHECK(covered >= 10e6 - 2 * s.binHz && covered <= 10e6 + 2 * s.binHz, "stitched width %.3f MHz", covered / 1e6);
    CHECK(std::fabs(s.startHz - 95e6) < 1, "start %.1f", s.startHz);
    CHECK(s.bins() >= 900 && s.bins() <= 1100, "bins %zu", s.bins());

    const int cols = 500;
    const auto col = panoramaColumns(s, cols);
    CHECK((int)col.size() == cols, "columns %zu", col.size());
    // noise level of the columns, then each tone must stand well above it in exactly its column (+-1)
    std::vector<float> sorted(col); std::sort(sorted.begin(), sorted.end());
    const float noise = sorted[sorted.size() / 2];
    for (auto& tn : r.tones) {
        const int want = (int)((tn.first - s.startHz) / (s.bins() * s.binHz) * cols);
        int best = 0; for (int i = 0; i < cols; i++) if (col[i] > col[best]) { /* global max below */ }
        float mx = -1e9f; int at = -1;
        for (int i = std::max(0, want - 2); i <= std::min(cols - 1, want + 2); i++) if (col[i] > mx) { mx = col[i]; at = i; }
        (void)best;
        CHECK(mx > noise + 20, "tone %.2f MHz: %.1f dB vs noise %.1f", tn.first / 1e6, mx, noise);
        CHECK(std::abs(at - want) <= 1, "tone %.2f MHz at column %d, wanted %d", tn.first / 1e6, at, want);
    }
    // no bin falls into an empty column gap: every column is filled
    for (int i = 0; i < cols; i++) CHECK(col[i] > -149.f, "column %d empty", i);
    CHECK(panoramaColumns(Sweep(), 10).size() == 10 && panoramaColumns(Sweep(), 10)[0] == -150.f, "empty sweep");

    // gain flattening: the panorama asks for it; the pure step plan puts the seams level, a strong signal on a seam does not move them
    CHECK(c.flattenHops, "the panorama flattens its hops");
    {
        const size_t U = 100, H = 5;
        const float gdb[H] = {0, 3, -2, 5, 1};
        std::vector<float> db(U * H);
        for (size_t h = 0; h < H; h++) for (size_t j = 0; j < U; j++) db[h * U + j] = -60.f + gdb[h] + 0.01f * (float)(j % 7);
        db[2 * U + 3] += 30.f;   // a signal in the first edge bins of hop 2
        const std::vector<float> g = flattenHopGains(db, U, 8);
        CHECK(g.size() == H, "offsets %zu", g.size());
        for (size_t h = 0; h + 1 < g.size(); h++) {
            const float diff = (db[h * U + U - 1] + g[h]) - (db[(h + 1) * U] + g[h + 1]);
            CHECK(std::fabs(diff) < 0.2f, "seam %zu off by %.2f dB", h, diff);
        }
        for (float v : flattenHopGains(std::vector<float>(3 * U, -50.f), U, 8)) CHECK(std::fabs(v) < 1e-6f, "flat hops moved by %.3f", v);
        CHECK(flattenHopGains(db, 0, 8).empty(), "no hop width, no offsets");
    }
    // end to end: a radio whose gain steps between retunes. Unflattened, the seams show the steps; flattened, they do not
    {
        auto seamJump = [](const Sweep& sw) {
            const size_t U = (size_t)sw.binsPerHop, K = 40;   // 40 bins a side: the mean's noise is the limit at 10
            float worst = 0;
            for (size_t h = 1; h < (size_t)sw.hops; h++) {
                const size_t seam = h * U;
                if (seam < K || seam + K > sw.bins()) continue;
                float L = 0, R = 0;
                for (size_t k = 0; k < K; k++) { L += sw.db[seam + k]; R += sw.db[seam - 1 - k]; }
                worst = std::max(worst, std::fabs(L - R) / K);
            }
            return worst;
        };
        FakeRadio gr;
        gr.gainDb = [](double hz) { return hz < 98e6 ? 0.0 : hz < 101e6 ? 4.0 : hz < 103e6 ? -3.0 : 1.5; };
        SweepConfig cf = c;
        cf.flattenHops = false;
        Sweep raw, flat;
        CHECK(runSweep(gr, cf, raw, err), "raw sweep: %s", err.c_str());
        CHECK(runSweep(gr, c, flat, err), "flat sweep: %s", err.c_str());
        const double jr = seamJump(raw), jf = seamJump(flat);
        {   // DIAG_PANO: per seam, the check's own step on the raw and flattened traces, the offsets applied, and the bin noise
            const size_t U = (size_t)raw.binsPerHop, K = 40;
            const std::vector<float> og = flattenHopGains(raw.db, U, std::max<size_t>(8, U / 2));
            double m = 0, v = 0; size_t nn = 0;
            for (size_t j = U / 4; j < 3 * U / 4 && j < raw.bins(); j++) { m += raw.db[j]; nn++; }
            m /= nn;
            for (size_t j = U / 4; j < 3 * U / 4 && j < raw.bins(); j++) v += (raw.db[j] - m) * (raw.db[j] - m);
            printf("DIAG_PANO U=%zu hops=%d raw_bins=%zu flat_bins=%zu bin_sd=%.3f dB expect_seam_sd=%.3f dB\n", U, raw.hops, raw.bins(), flat.bins(), std::sqrt(v / nn), std::sqrt(v / nn) * std::sqrt(2.0 / K));
            for (size_t h = 1; h < (size_t)raw.hops; h++) {
                const size_t seam = h * U;
                if (seam < K || seam + K > raw.bins() || seam + K > flat.bins()) continue;
                float rl = 0, rr = 0, fl = 0, fr = 0;
                for (size_t k = 0; k < K; k++) { rl += raw.db[seam + k]; rr += raw.db[seam - 1 - k]; fl += flat.db[seam + k]; fr += flat.db[seam - 1 - k]; }
                printf("DIAG_PANO seam %zu raw_step %.2f flat_step %.2f offset_left %.2f offset_right %.2f\n", h, (rl - rr) / K, (fl - fr) / K, og[h - 1], og[h]);
            }
        }
        CHECK(jr > 2.0, "unflattened seams should show the gain steps: %.2f dB", jr);
        CHECK(jf < 0.5, "flattened seams: %.2f dB", jf);
    }

    printf(fails ? "FAILED %d\n" : "panorama OK\n", fails);
    return fails ? 1 : 0;
}
