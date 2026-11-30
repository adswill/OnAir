// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Olivia / Contestia receiver measurements (prints tables): decoding threshold of the common tone / bandwidth pairs, tuning and clock errors,
// a random start time, Watterson fading (ITU-R moderate and poor), and noise alone. The quick run takes a few trials per point,
// ONAIR_TEST_LONG=1 many more. Checks only that nothing is decoded from noise and that the clean signal decodes.
#include "dect2/hfdig/hfdig_gen.h"
#include "dect2/hfdig/hfdig_kbd.h"
#include "../common/test_util.h"
#include "../common/watterson.h"
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using namespace dect2;

struct Noise {
    uint64_t s;
    explicit Noise(uint64_t seed) : s(seed * 2654435761ULL + 4242) {}
    double u() { s = s * 6364136223846793005ULL + 1442695040888963407ULL; return ((s >> 11) + 0.5) / 9007199254740992.0; }
    double g() { return std::sqrt(-2 * std::log(u())) * std::cos(6.283185307179586 * u()); }
};

struct Mode { int fam, tones, bw; const char* name; };
static const Mode kModes[] = {
    {KbdOlivia, 4, 125, "Olivia 4/125"}, {KbdOlivia, 8, 250, "Olivia 8/250"}, {KbdOlivia, 8, 500, "Olivia 8/500"},
    {KbdOlivia, 16, 500, "Olivia 16/500"}, {KbdOlivia, 32, 1000, "Olivia 32/1000"}, {KbdContestia, 16, 500, "Contestia 16/500"},
};

static KbdTxConfig txFor(const Mode& m) {
    KbdTxConfig c;
    c.cfg.family = m.fam; c.cfg.tones = m.tones; c.cfg.bandwidth = m.bw;
    c.text = "LY0AIR TEST 73 ";
    return c;
}
static int bitsOf(const Mode& m) { int b = 0; for (int t = m.tones; t > 1; t >>= 1) b++; return b; }
static double blockSec(const Mode& m) {
    const int symLen = 1 << (bitsOf(m) + 7 - (int)std::lround(std::log2(m.bw / 125.0)));
    return (m.fam == KbdOlivia ? 64.0 : 32.0) * (symLen / 2) / 8000.0;
}

static std::vector<float> gen(const KbdTxConfig& c, double sec, double* power) {
    auto tx = makeKbdTx(c);
    std::vector<float> a((size_t)(sec * 8000));
    tx->generate(a.data(), a.size());
    double p = 0; size_t n = 0;
    for (size_t i = 8000; i < a.size(); i++) { p += (double)a[i] * a[i]; n++; }
    *power = p / (double)std::max<size_t>(1, n);
    return a;
}

// Hilbert FIR (Hamming, 255 taps): the analytic signal for the complex channel simulator
static std::vector<std::complex<float>> analytic(const std::vector<float>& x) {
    const int H = 127;
    std::vector<float> h(2 * H + 1, 0.f);
    for (int k = -H; k <= H; k++) if (k & 1) h[(size_t)(k + H)] = (float)(2.0 / (M_PI * k) * (0.54 + 0.46 * std::cos(M_PI * k / (H + 1))));
    std::vector<std::complex<float>> y(x.size());
    for (size_t i = 0; i < x.size(); i++) {
        float im = 0;
        for (int k = -H; k <= H; k++) { if (!(k & 1)) continue; const long j = (long)i - k; if (j >= 0 && j < (long)x.size()) im += h[(size_t)(k + H)] * x[(size_t)j]; }
        y[i] = {x[i], im};
    }
    return y;
}

struct Imp { int fading = 0; int delay = 0; unsigned seed = 1; };   // fading: 0 none, 1 moderate, 2 poor

// one trial: the audio through the channel, noise at snrDb (signal power over the noise power in 2500 Hz), decoded until the key is seen
static bool trial(const std::vector<float>& audio, double sigPower, const KbdTxConfig& tx, double snrDb, const Imp& imp, double* secOut = nullptr) {
    std::vector<float> a((size_t)imp.delay, 0.f);
    a.insert(a.end(), audio.begin(), audio.end());
    if (imp.fading) {
        watterson::Cfg wc = imp.fading == 1 ? watterson::ituModerate(imp.seed) : watterson::ituPoor(imp.seed);
        wc.fs = 8000;
        const auto y = watterson::apply(analytic(a), wc);
        for (size_t i = 0; i < a.size(); i++) a[i] = y[i].real() * 1.41421356f;   // the real part of a unit-power analytic signal has half its power
    }
    const double sigma = std::sqrt(sigPower / std::pow(10.0, snrDb / 10.0) * 4000.0 / 2500.0);
    auto dec = makeKbdDecoder();
    KbdConfig k = tx.cfg; k.autoCentre = false;
    dec->setConfig(k);
    Noise nz(imp.seed * 7919 + (uint64_t)(snrDb * -10 + 1000));
    HfdigKbdTelemetry t;
    const std::string key = "LY0AIR TEST 73";
    for (size_t pos = 0; pos < a.size(); pos += 800) {
        const size_t n = std::min<size_t>(800, a.size() - pos);
        std::vector<float> b(a.begin() + (long)pos, a.begin() + (long)(pos + n));
        for (float& v : b) v += (float)(sigma * nz.g());
        dec->feedAudio(b.data(), b.size());
        if ((pos / 800) % 5 == 4) { dec->telemetry(t); if (t.text.find(key) != std::string::npos) { if (secOut) *secOut = (double)(pos + n) / 8000.0; return true; } }
    }
    dec->telemetry(t);
    return t.text.find(key) != std::string::npos;
}

static int count(const std::vector<float>& audio, double p, const KbdTxConfig& tx, double snr, int trials, int fading, double sep) {
    int ok = 0;
    for (int i = 0; i < trials; i++) {
        Imp imp; imp.fading = fading; imp.seed = (unsigned)i + 1;
        imp.delay = (int)(std::fmod(i * 0.381966, 1.0) * sep);   // the start falls on a different part of the symbol each trial
        ok += trial(audio, p, tx, snr, imp);
    }
    return ok;
}

int main() {
    const bool lng = std::getenv("ONAIR_TEST_LONG") != nullptr;
    const int T = lng ? 40 : 4;
    printf("OLIVIA-MEAS trials per point %d\n", T);
    {   // threshold sweep
        printf("OLIVIA-MEAS threshold: decodes out of %d per SNR (dB in 2.5 kHz)\n", T);
        for (const Mode& m : kModes) {
            KbdTxConfig tx = txFor(m);
            const double bs = blockSec(m);
            const double secs = bs * ((15 + bitsOf(m) - 1) / bitsOf(m) + 12);
            double p; const auto audio = gen(tx, secs, &p);
            const double sep = bs / (m.fam == KbdOlivia ? 64.0 : 32.0) * 8000.0;
            std::string line; int zeros = 0; int c0 = count(audio, p, tx, 30, 1, 0, 0);
            CHECK(c0 == 1, "%s clean not decoded", m.name);
            double thr = 99;
            for (double snr = -4; snr >= -26 && zeros < 2; snr -= 2) {
                const int c = count(audio, p, tx, snr, T, 0, sep);
                char b[32]; snprintf(b, sizeof b, " %.0f:%d", snr, c); line += b;
                if (c * 2 >= T) thr = snr;
                zeros = c == 0 ? zeros + 1 : 0;
            }
            printf("OLIVIA-MEAS %-17s thr(50%%) %4.0f dB |%s\n", m.name, thr, line.c_str());
        }
    }
    {   // impairments on 16/500 and 32/1000 close to their thresholds
        printf("OLIVIA-MEAS impairments (decodes out of %d)\n", T);
        for (int mi : {3, 4}) {
            const Mode& m = kModes[mi];
            const double snr = mi == 3 ? -14 : -13;   // at the 50% to 90% point of a plain signal: an impairment that costs 1 dB or more shows
            const double spacing = m.bw / (double)m.tones;
            const double bs = blockSec(m);
            const double secs = bs * ((15 + bitsOf(m) - 1) / bitsOf(m) + 14);
            const double sep = bs / 64.0 * 8000.0;
            struct Case { const char* name; double off, ppm; };
            const Case cases[] = {{"plain", 0, 0}, {"offset -spacing", -spacing, 0}, {"offset +spacing", spacing, 0}, {"offset -100 Hz", -100, 0},
                                  {"offset +100 Hz", 100, 0}, {"offset +40 Hz", 40, 0}, {"-100 ppm", 0, -100}, {"+100 ppm", 0, 100}, {"+300 ppm", 0, 300}};
            for (const Case& c : cases) {
                KbdTxConfig tx = txFor(m); tx.offsetHz = c.off; tx.clockPpm = c.ppm;
                double p; const auto audio = gen(tx, secs, &p);
                tx.offsetHz = 0;   // the receiver is tuned to the nominal centre
                printf("OLIVIA-MEAS %-14s %-17s at %3.0f dB: %d\n", m.name, c.name, snr, count(audio, p, tx, snr, T, 0, sep));
            }
            for (int f : {1, 2}) {
                KbdTxConfig tx = txFor(m);
                double p; const auto audio = gen(tx, secs * 1.5, &p);
                for (double s : {-10.0, -13.0, -16.0}) printf("OLIVIA-MEAS %-14s Watterson %-8s at %3.0f dB: %d\n", m.name, f == 1 ? "moderate" : "poor", s, count(audio, p, tx, s, T, f, sep));
            }
        }
    }
    {   // noise alone
        const double sec = lng ? 300 : 90;
        int total = 0;
        for (const Mode& m : kModes) {
            KbdTxConfig tx = txFor(m);
            auto dec = makeKbdDecoder();
            KbdConfig k = tx.cfg; k.autoCentre = false;
            dec->setConfig(k);
            Noise nz(99);
            std::vector<float> b(800);
            for (int i = 0; i < (int)(sec * 10); i++) { for (float& v : b) v = (float)(0.1 * nz.g()); dec->feedAudio(b.data(), b.size()); }
            HfdigKbdTelemetry t; dec->telemetry(t);
            printf("OLIVIA-MEAS noise only %-17s %.0f s: %llu characters\n", m.name, sec, (unsigned long long)t.chars);
            total += (int)t.chars;
        }
        CHECK(total == 0, "noise alone gave %d characters", total);
    }
    printf(fails ? "FAILED %d\n" : "ok\n", fails);
    return fails ? 1 : 0;
}
