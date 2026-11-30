// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The analogue TV FM sound extension (atv_fm_pll.h): a 1 kHz tone on a 50 kHz deviation FM carrier (B/G sound) at 6, 8 and 10 dB C/N, the noise
// in the 250 kHz sample band. The phase-locked loop gives a higher audio SNR than the discriminator there; at 40 dB both give the same tone.
// Audio SNR: after a 16-sample boxcar (a low-pass of about 15 kHz), the 1 kHz tone is fitted over whole cycles and the rest is the noise.
// Simulated signals only.
#include "dect2/atv/atv_fm_pll.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: " __VA_ARGS__); printf("\n"); fails++; } } while (0)

namespace {

const double kPi = 3.14159265358979323846;
const double kFs = 250000;                           // the FM discriminator rate of atv_front.cpp is about this
const double kFm = 1000;                             // the test tone
const double kDev = 50000;                           // B/G sound deviation
const double kBeta = kDev / kFm;                     // modulation index
const size_t kN = 300000;                           // 1.2 s
const size_t kSkip = 25000;                          // 0.1 s for the loop to lock; the rest is 1100 whole tone cycles
const size_t kBox = 16;                              // boxcar, about 15 kHz

struct Rng {
    uint64_t s = 0x9E3779B97F4A7C15ull;
    double uni() { s ^= s << 13; s ^= s >> 7; s ^= s << 17; return ((s >> 11) + 0.5) / 9007199254740992.0; }
    double gauss() { return std::sqrt(-2 * std::log(uni())) * std::cos(2 * kPi * uni()); }
};

// unit carrier with complex noise of total power 10^(-cn/10) in the sample band
void makeSignal(double cnDb, std::vector<float>& ii, std::vector<float>& qq) {
    Rng rng;
    const double sigma = std::sqrt(std::pow(10.0, -cnDb / 10) / 2);   // each of I and Q
    ii.resize(kN); qq.resize(kN);
    for (size_t n = 0; n < kN; n++) {
        const double th = kBeta * std::sin(2 * kPi * kFm * (double)n / kFs);
        ii[n] = (float)(std::cos(th) + sigma * rng.gauss());
        qq[n] = (float)(std::sin(th) + sigma * rng.gauss());
    }
}

// the discriminator as in atv_front.cpp: the phase step between samples, in Hz
void discriminator(const std::vector<float>& ii, const std::vector<float>& qq, std::vector<float>& f) {
    f.assign(kN, 0.f);
    for (size_t n = 1; n < kN; n++) {
        const double re = ii[n] * ii[n - 1] + qq[n] * qq[n - 1];
        const double im = qq[n] * ii[n - 1] - ii[n] * qq[n - 1];
        f[n] = (float)(std::atan2(im, re) * kFs / (2 * kPi));
    }
}

struct Meas { double amp, snrDb; };

Meas measure(const std::vector<float>& f) {
    std::vector<double> y(kN, 0.0);
    for (size_t n = kSkip; n < kN; n++) {
        double acc = 0;
        for (size_t k = 0; k < kBox; k++) acc += f[n - k] / kDev;
        y[n] = acc / kBox;
    }
    const double w = 2 * kPi * kFm / kFs;
    const size_t L = kN - kSkip;
    double a = 0, b = 0;
    for (size_t n = kSkip; n < kN; n++) { a += y[n] * std::cos(w * n); b += y[n] * std::sin(w * n); }
    a = 2 * a / L; b = 2 * b / L;
    double res = 0;
    for (size_t n = kSkip; n < kN; n++) {
        const double r = y[n] - a * std::cos(w * n) - b * std::sin(w * n);
        res += r * r;
    }
    res /= L;
    const double tone = (a * a + b * b) / 2;
    return Meas{std::sqrt(a * a + b * b), 10 * std::log10(tone / std::max(res, 1e-30))};
}

}  // namespace

int main() {
    const double cns[] = {6, 8, 10, 40};
    std::vector<float> ii, qq, fd, fp(kN);
    for (double cn : cns) {
        makeSignal(cn, ii, qq);
        discriminator(ii, qq, fd);
        dect2::AtvFmPll pll;
        pll.configure(kFs);                  // the header's default loop (10 kHz)
        pll.process(ii.data(), qq.data(), kN, fp.data());
        const Meas md = measure(fd), mp = measure(fp);
        printf("BENCH C/N %g dB: audio SNR discriminator %.1f dB, PLL %.1f dB (tone %.4f / %.4f)\n", cn, md.snrDb, mp.snrDb, md.amp, mp.amp);
        if (cn >= 40) {
            const double off = std::fabs(20 * std::log10(mp.amp / md.amp));
            CHECK(off <= 0.5, "clean: PLL tone %.3f dB off the discriminator's", off);
        } else {
            CHECK(mp.snrDb > md.snrDb, "C/N %g dB: PLL SNR %.1f dB not above the discriminator's %.1f dB", cn, mp.snrDb, md.snrDb);
        }
    }
    if (fails) { printf("atv_sound_ext: %d failure(s)\n", fails); return 1; }
    printf("atv_sound_ext: ok\n");
    return 0;
}
