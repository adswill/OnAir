// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// P25 simulcast CQPSK test signal (p25_cqpsk.h): (1) the modulated symbols have a nearly constant magnitude at the symbol instants and
// their pi/4 phase steps are the dibits, read back by a matched filter and a differential detector; (2) the two-path channel output is
// the sum of the direct path and the delayed copy.
#include "dect2/p25/p25_cqpsk.h"
#include "dect2/p25/p25_proto.h"
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>
using namespace dect2;
#include "../common/test_util.h"

int main() {
    const double rate = 48000;            // 10 samples per 4800-baud symbol
    const int sps = 10, span = 6;
    const size_t N = 400;
    std::mt19937 rng(49);
    std::vector<int8_t> levels(N);
    for (auto& l : levels) l = (int8_t)p25::dibitToSym((int)(rng() & 3));

    // matched RRC on receive (the TX and RX RRC pair gives a raised cosine, zero ISI at the symbol instants)
    std::vector<cf32> y = p25CqpskModulate(levels, rate, 1.0, 0.2, span);
    CHECK(y.size() == (N + 2 * (size_t)span) * sps, "length %zu", y.size());
    const std::vector<double> g = p25RrcTaps(sps, 0.2, span);
    auto matched = [&](size_t symbolIdx) {   // matched-filter output at the instant of output symbol symbolIdx
        const size_t m = (symbolIdx + (size_t)span) * sps;
        cf32 acc(0.f, 0.f);
        for (int j = -span * sps; j <= span * sps; j++) acc += y[m + j] * (float)g[(size_t)(j + span * sps)];
        return acc;
    };

    // (1) constant envelope at the instants after the matched filter, and phase steps decoded back to the dibits
    float mn = 1e9f, mx = 0.f;
    for (size_t k = 2 * span; k + 2 * span < N; k++) {
        const float m = std::abs(matched(k));
        mn = std::fmin(mn, m); mx = std::fmax(mx, m);
    }
    printf("matched instant magnitude min %.3f max %.3f ratio %.3f\n", mn, mx, mx / mn);
    CHECK(mn > 0.f && mx / mn < 1.1f, "magnitude ratio %.3f", mx / mn);

    // differential phase of consecutive matched-filter instants
    const double unit = 3.14159265358979323846 / 4;
    int bad = 0, odd = 0, checked = 0;
    double worst = 0;
    for (size_t k = 2 * span + 1; k + 2 * span < N; k++) {
        cf32 z[2];
        for (int q = 0; q < 2; q++) z[q] = matched(k - 1 + (size_t)q);
        const double d = std::arg(z[1] * std::conj(z[0]));
        const double steps = d / unit;
        const int qs = ((int)std::lround(steps) % 8 + 8) % 8;
        const double err = std::fabs(steps - std::lround(steps));
        if (err > worst) worst = err;
        if (qs & 1) odd++;
        const int want = levels[k] & 7;
        if (qs != want) bad++;
        checked++;
    }
    printf("phase steps checked %d, odd (45/135 deg) %d, mismatched dibits %d, worst phase error %.4f pi/4 units\n", checked, odd, bad, worst);
    CHECK(bad == 0, "%d dibits mismatched", bad);
    CHECK(odd == checked, "%d of %d steps not odd multiples of 45 deg", checked - odd, checked);
    CHECK(worst < 0.1, "phase error %.4f", worst);

    // (2) two-path channel: y[n] = x[n] + a x[n - d], d = 5 samples (100 us at 48 kHz), 6 dB down, no noise
    const double delayUs = 100, relDb = -6;
    const size_t d = 5;
    const float a = (float)std::pow(10.0, relDb / 20.0);
    std::vector<cf32> x = y;
    std::vector<cf32> ch = p25TwoPathChannel(x, rate, delayUs, relDb, 0.0);
    double maxErr = 0;
    for (size_t n = 0; n < x.size(); n++) {
        const cf32 want = x[n] + (n >= d ? a * x[n - d] : cf32(0.f, 0.f));
        maxErr = std::fmax(maxErr, (double)std::abs(ch[n] - want));
    }
    printf("two-path max error %.2e\n", maxErr);
    CHECK(maxErr < 1e-6, "two-path output differs from the sum of copies by %.2e", maxErr);

    return testSummary("p25_cqpsk_gen");
}
