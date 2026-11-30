// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The adaptive sound IF bandwidth of the analogue TV FM sound (atv_fm_ifbw.h): a 1 kHz tone at 25 kHz deviation settles near 80 kHz
// (2 x (25 + 15)), at 50 kHz deviation near 130 kHz; once settled it holds still; a one-second burst of noise moves it by less than 10 %.
// Simulated input only, at the sound IF rate of 250 kHz.
#include "dect2/atv/atv_fm_ifbw.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: " __VA_ARGS__); printf("\n"); fails++; } } while (0)

namespace {

const double kFs = 250000;                         // the sound IF rate of atv_front.cpp is about this
const double kTone = 1000;                         // the test tone, Hz
const size_t kBlock = 2500;                        // 10 ms blocks, as the sound path delivers them

// feed `seconds` of a tone at `devHz` deviation; returns the width after each block (Hz)
std::vector<double> feedTone(dect2::AtvFmIfBw& t, double devHz, double seconds, size_t& n) {
    std::vector<double> w;
    std::vector<float> f(kBlock);
    const size_t total = (size_t)(seconds * kFs);
    for (size_t i = 0; i < total; i += kBlock) {
        for (size_t j = 0; j < kBlock; j++) f[j] = (float)(devHz * std::sin(2 * 3.14159265358979323846 * kTone * (double)(n + j) / kFs));
        n += kBlock;
        t.update(f.data(), kBlock);
        w.push_back(t.widthHz());
    }
    return w;
}

}  // namespace

int main() {
    // 25 kHz deviation: settles near 80 kHz and holds still
    {
        dect2::AtvFmIfBw t;
        t.configure(kFs);
        size_t n = 0;
        std::vector<double> w = feedTone(t, 25e3, 6.0, n);
        const double end = w.back();
        printf("25 kHz deviation: width %.1f kHz after 6 s\n", end / 1e3);
        CHECK(std::fabs(end - 80e3) < 8e3, "25 kHz deviation: width %.1f kHz, want about 80 kHz", end / 1e3);
        // the last second moves by under 1 %
        double lo = end, hi = end;
        for (size_t i = w.size() - 100; i < w.size(); i++) { lo = std::min(lo, w[i]); hi = std::max(hi, w[i]); }
        CHECK((hi - lo) < 0.01 * end, "25 kHz deviation: width still moving in the last second (%.1f .. %.1f kHz)", lo / 1e3, hi / 1e3);
    }
    // 50 kHz deviation: settles near 130 kHz
    {
        dect2::AtvFmIfBw t;
        t.configure(kFs);
        size_t n = 0;
        std::vector<double> w = feedTone(t, 50e3, 6.0, n);
        const double end = w.back();
        printf("50 kHz deviation: width %.1f kHz after 6 s\n", end / 1e3);
        CHECK(std::fabs(end - 130e3) < 13e3, "50 kHz deviation: width %.1f kHz, want about 130 kHz", end / 1e3);
    }
    // a one-second burst of noise after the tone: the width moves by less than 10 %
    {
        dect2::AtvFmIfBw t;
        t.configure(kFs);
        size_t n = 0;
        feedTone(t, 25e3, 4.0, n);
        const double before = t.widthHz();
        uint64_t s = 0x9E3779B97F4A7C15ull;
        std::vector<float> f(kBlock);
        double worst = 0;
        for (size_t i = 0; i < (size_t)kFs; i += kBlock) {
            for (size_t j = 0; j < kBlock; j++) {
                s ^= s << 13; s ^= s >> 7; s ^= s << 17;
                f[j] = (float)((double)(s >> 11) / 9007199254740992.0 * 2 - 1) * 200e3f;   // uniform +-200 kHz: a loud burst
            }
            t.update(f.data(), kBlock);
            worst = std::max(worst, std::fabs(t.widthHz() - before) / before);
        }
        printf("noise burst: widest move %.1f %% from %.1f kHz\n", worst * 100, before / 1e3);
        CHECK(worst < 0.10, "noise burst: width moved %.1f %%, limit 10 %%", worst * 100);
    }
    printf(fails ? "test_atv_sound_if: FAILED (%d)\n" : "test_atv_sound_if: all passed\n", fails);
    return fails ? 1 : 0;
}
