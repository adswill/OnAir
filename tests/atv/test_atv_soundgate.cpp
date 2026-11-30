// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The analogue TV FM sound gate (atv_soundgate.h): on a speech-like signal at 8 dB CNR the noise gate (switched on) gives fewer clicks and less noise in the
// pauses than the raw audio; at 30 dB the audio passes unchanged apart from the look-ahead delay. Simulated signals only.
#include "dect2/atv/atv_soundgate.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: " __VA_ARGS__); printf("\n"); fails++; } } while (0)

namespace {

const double kPi = 3.14159265358979323846;
const double kFs = 250000;                           // the FM sound rate of atv_front.cpp is about this
const size_t kN = 750000;                            // 3 s
const size_t kPeriod = 112500, kOn = 75000;          // a syllable of 0.3 s every 0.45 s

struct Rng {
    uint64_t s = 0x9E3779B97F4A7C15ull;
    double uni() { s ^= s << 13; s ^= s >> 7; s ^= s << 17; return ((s >> 11) + 0.5) / 9007199254740992.0; }
    double gauss() { return std::sqrt(-2 * std::log(uni())) * std::cos(2 * kPi * uni()); }
};

struct Sig {
    std::vector<float> clean, x, disc;               // audio (clean and as received) and the discriminator, full deviation = 1
    std::vector<char> pause;
};

// speech-like: syllables with two formants and pauses; white noise at cnrDb below the speech rms in the discriminator and the audio;
// clicks (amplitude 3, about one every 75 ms) in the audio, and in the discriminator too when clickDisc is set
Sig make(double cnrDb, bool clicks, bool clickDisc) {
    Sig s;
    s.clean.resize(kN); s.x.resize(kN); s.disc.resize(kN); s.pause.resize(kN);
    for (size_t j = 0; j < kN; j++) {
        const size_t ph = j % kPeriod;
        const double t = (double)j / kFs;
        const double env = ph < kOn ? std::pow(std::sin(kPi * (double)ph / (double)kOn), 2) : 0.0;
        s.clean[j] = (float)(env * (0.2 * std::sin(2 * kPi * 350 * t) + 0.2 * std::sin(2 * kPi * 1100 * t)));
        s.pause[j] = ph >= kOn + 5000;
    }
    double ss = 0;
    for (float v : s.clean) ss += (double)v * v;
    const double sigma = std::sqrt(ss / kN) * std::pow(10.0, -cnrDb / 20);
    Rng noise, clk;
    for (size_t j = 0; j < kN; j++) {
        s.x[j] = s.clean[j] + (float)(sigma * noise.gauss());
        s.disc[j] = s.clean[j] + (float)(sigma * noise.gauss());
        if (clicks && clk.uni() < 1.0 / 18750) {
            s.x[j] += 3.f;
            if (clickDisc) s.disc[j] += 3.f;
        }
    }
    return s;
}

// the audio for each input sample j (out[j] belongs to input j): the raw input, or the gate's output read back after its look-ahead
// gate: the click suppressor runs; muteGate: the noise gate is switched on too (off by default)
std::vector<float> run(const Sig& s, bool gate, bool muteGate = false) {
    std::vector<float> y(s.x);
    if (gate) {
        dect2::AtvSoundGate g;
        g.configure(kFs);
        g.setGateOn(muteGate);
        g.process(y.data(), kN);
        for (size_t j = 0; j + dect2::AtvSoundGate::kDelay < kN; j++) y[j] = y[j + dect2::AtvSoundGate::kDelay];
    }
    return y;
}

// samples where the audio jumps away from the mean of its neighbours by more than 1.5 (a click is 3; the noise tops out near 0.6)
int clicksIn(const std::vector<float>& y, size_t m) {
    int c = 0;
    for (size_t j = 1; j + 1 < m; j++) if (std::fabs(y[j] - 0.5 * (y[j - 1] + y[j + 1])) > 1.5) c++;
    return c;
}

double pauseRms(const std::vector<float>& y, const Sig& s, size_t m) {
    double acc = 0; size_t k = 0;
    for (size_t j = 0; j < m; j++) if (s.pause[j]) { const double e = y[j] - s.clean[j]; acc += e * e; k++; }
    return std::sqrt(acc / std::max<size_t>(k, 1));
}

} // namespace

int main() {
    using dect2::AtvSoundGate;
    const size_t m = kN - AtvSoundGate::kDelay;      // inputs with an output inside the stream

    // 30 dB: the gate stays open and the audio is the input, delayed by the look-ahead and nothing else
    {
        const Sig s = make(30, false, false);
        const std::vector<float> g = run(s, true);
        double worst = 0;
        for (size_t j = 0; j < m; j++) worst = std::max(worst, (double)std::fabs(g[j] - s.x[j]));
        CHECK(worst < 1e-6, "30 dB: the gate changed the audio (max difference %g)\n", worst);
    }

    // 30 dB, clicks in the audio only: the click suppressor alone takes them out
    {
        const Sig s = make(30, true, false);
        const int raw = clicksIn(s.x, m), gated = clicksIn(run(s, true), m);
        CHECK(raw > 20, "30 dB clicks: only %d clicks in the raw audio, the test is not measuring anything\n", raw);
        CHECK(gated * 10 < raw, "30 dB clicks: %d with the suppressor, %d without\n", gated, raw);
    }

    // 8 dB CNR, clicks in the audio and the discriminator: fewer clicks and less noise in the pauses with the gate
    {
        const Sig s = make(8, true, true);
        const std::vector<float> raw = run(s, false), gated = run(s, true, true);
        const int cr = clicksIn(raw, m), cg = clicksIn(gated, m);
        const double pr = pauseRms(raw, s, m), pg = pauseRms(gated, s, m);
        CHECK(cr > 20, "8 dB: only %d clicks in the raw audio\n", cr);
        CHECK(cg * 10 < cr, "8 dB: %d clicks with the gate, %d without\n", cg, cr);
        CHECK(pg < 0.2 * pr, "8 dB: pause noise %g with the gate, %g without\n", pg, pr);
        // the speech is kept: the gated audio still follows the clean speech in the syllables (gain near 1, noise uncorrelated)
        double num = 0, den = 0, numRaw = 0;
        for (size_t j = 0; j < m; j++) if (!s.pause[j]) {
            num += (double)gated[j] * s.clean[j]; numRaw += (double)raw[j] * s.clean[j]; den += (double)s.clean[j] * s.clean[j];
        }
        CHECK(num > 0.85 * den, "8 dB: speech kept only %.2f with the gate (%.2f without)\n", num / den, numRaw / den);
    }

    if (fails) { printf("atv_soundgate: %d failure(s)\n", fails); return 1; }
    printf("atv_soundgate: ok\n");
    return 0;
}
