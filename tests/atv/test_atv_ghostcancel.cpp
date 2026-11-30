// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Analogue TV ghost canceller: a line-like signal with a -10 dB echo at 1.5 us (13.5 Msps), canceller started from rough delay and gain, trained on the
// known parts (sync, back porch, burst) and checked on later lines. With no echo the output must equal the input. Simulated.
#include "dect2/atv/atv_ghostcancel.h"
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>
using dect2::AtvGhostCanceller;

static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: " __VA_ARGS__); printf("\n"); fails++; } } while (0)

static constexpr double kFs = 13.5;                      // samples per microsecond
static constexpr int kLine = 864;                        // one 64 us line
static constexpr int kSync = 63, kPorch = 63, kBurst = 64;   // 4.7 us sync, 4.7 us back porch, burst (all known)
static constexpr double kPi = 3.14159265358979323846;
static constexpr double kDelay = 1.5 * kFs;              // echo delay, 20.25 samples
static constexpr double kEchoGain = 0.31622776601683794; // -10 dB amplitude

struct Stream { std::vector<float> s, x, clean; size_t trainN, total; };

// s: a line with a known sync, back porch and burst, and a picture of random steps (unknown to the canceller, clean = NaN there)
static Stream makeStream(int trainLines, int evalLines, double echoGain, double delay) {
    std::mt19937 rng(49);
    std::uniform_real_distribution<float> level(0.1f, 0.9f);
    Stream st;
    const int lines = trainLines + evalLines;
    st.total = (size_t)lines * kLine; st.trainN = (size_t)trainLines * kLine;
    st.s.assign(st.total, 0.f); st.clean.assign(st.total, 0.f);
    for (int l = 0; l < lines; l++) {
        float* s = &st.s[(size_t)l * kLine];
        float* c = &st.clean[(size_t)l * kLine];
        for (int k = 0; k < kLine; k++) {
            if (k < kSync) { s[k] = -0.4f; c[k] = s[k]; }
            else if (k < kSync + kPorch) { s[k] = 0.f; c[k] = s[k]; }
            else if (k < kSync + kPorch + kBurst) { s[k] = (float)(0.15 * std::sin(2 * kPi * 4.43 / kFs * (k - kSync - kPorch))); c[k] = s[k]; }
            else { s[k] = 0; c[k] = NAN; }
        }
        for (int k = kSync + kPorch + kBurst; k < kLine; k += 16) {     // picture: a random level every 16 samples
            const float v = level(rng);
            for (int j = k; j < k + 16 && j < kLine; j++) s[j] = v;
        }
    }
    // echo: windowed-sinc fractional delay of the picture, scaled by echoGain
    st.x = st.s;
    if (echoGain != 0) {
        for (size_t n = 0; n < st.total; n++) {
            double e = 0;
            for (int k = -16; k <= 16; k++) {
                const long m = (long)n - (long)std::floor(delay) - k;   // taps around n - delay
                if (m < 0 || m >= (long)st.total) continue;
                const double t = (double)k - (delay - std::floor(delay));  // distance from the true delay, in samples
                const double w = 0.5 * (1 + std::cos(kPi * t / 17.0));
                e += (t == 0 ? 1.0 : std::sin(kPi * t) / (kPi * t)) * w * st.s[(size_t)m];
            }
            st.x[n] = st.s[n] + (float)(echoGain * e);
        }
    }
    return st;
}

// residual echo after the canceller, relative to the clean signal, over the evaluation lines
static double residualDb(const Stream& st, double delayRough, double gainRough, bool train) {
    AtvGhostCanceller gc;
    gc.setInitial(delayRough, gainRough);
    if (train) gc.train(st.x.data(), st.clean.data(), st.trainN);
    else for (size_t n = 0; n < st.trainN; n++) gc.process(st.x[n]);   // same state, no adaptation
    double e = 0, p = 0;
    for (size_t n = st.trainN; n < st.total; n++) {
        const double y = gc.process(st.x[n]);
        e += (y - st.s[n]) * (y - st.s[n]);
        p += (double)st.s[n] * st.s[n];
    }
    return 10 * std::log10(e / p);
}

// as residualDb, but the training lines are only every 8th line; the others run the frozen taps
static double residualEvery8(const Stream& st, double delayRough, double gainRough) {
    AtvGhostCanceller gc;
    gc.setInitial(delayRough, gainRough);
    const size_t trainLines = st.trainN / kLine;
    for (size_t l = 0; l < trainLines; l++) {
        const float* x = &st.x[l * kLine];
        const float* c = &st.clean[l * kLine];
        if (l % 8 == 0) gc.train(x, c, kLine);
        else for (int k = 0; k < kLine; k++) gc.process(x[k]);
    }
    double e = 0, p = 0;
    for (size_t n = st.trainN; n < st.total; n++) {
        const double y = gc.process(st.x[n]);
        e += (y - st.s[n]) * (y - st.s[n]);
        p += (double)st.s[n] * st.s[n];
    }
    return 10 * std::log10(e / p);
}

int main() {
    // with an echo: rough start (+-2 samples, +-20 % gain) must reach -30 dB residual after training
    const Stream echo = makeStream(200, 20, kEchoGain, kDelay);
    for (double dd : {-2.0, 0.0, 2.0}) for (double gg : {0.8, 1.0, 1.2}) {
        const double r = residualDb(echo, kDelay + dd, kEchoGain * gg, true);
        printf("rough delay %+.0f samples, gain x%.1f: residual %.1f dB\n", dd, gg, r);
        CHECK(r < -30, "residual %.1f dB for delay %+.0f gain x%.1f", r, dd, gg);
    }
    // an exact seed (delay and gain of the echo) cancels it without any training: the seed alone is the canceller's job here
    const double untrained = residualDb(echo, kDelay, kEchoGain, false);
    printf("untrained, exact start: residual %.1f dB\n", untrained);
    CHECK(untrained < -30, "an exact seed should cancel without training (%.1f dB)", untrained);
    // the picture path trains on every 8th line only and runs the frozen taps on the rest: the same residual must come out
    const double sparse = residualEvery8(echo, kDelay + 2.0, kEchoGain * 1.2);
    printf("training on every 8th line, rough start: residual %.1f dB\n", sparse);
    CHECK(sparse < -30, "every-8th-line training residual %.1f dB", sparse);

    // without an echo: the start has no effect once trained, the output equals the input
    const Stream clean = makeStream(200, 20, 0.0, kDelay);
    AtvGhostCanceller gc;
    gc.setInitial(kDelay, 0.0);
    double worst = 0;
    for (size_t n = 0; n < clean.total; n++) worst = std::fmax(worst, std::fabs(gc.process(clean.x[n]) - clean.x[n]));
    printf("no echo, zero gain: max |out - in| %.2g\n", worst);
    CHECK(worst < 1e-3, "zero-gain output differs from input by %.3g", worst);

    gc.setInitial(kDelay + 2.0, 0.3);
    gc.train(clean.x.data(), clean.clean.data(), clean.trainN);
    worst = 0;
    for (size_t n = clean.trainN; n < clean.total; n++) worst = std::fmax(worst, std::fabs(gc.process(clean.x[n]) - clean.x[n]));
    printf("no echo, rough start trained: max |out - in| %.2g\n", worst);
    CHECK(worst < 1e-3, "trained output differs from input by %.3g", worst);

    printf(fails ? "atv_ghostcancel: %d FAILED\n" : "atv_ghostcancel: all passed\n", fails);
    return fails ? 1 : 0;
}
