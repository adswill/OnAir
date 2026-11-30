// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// DMR slot type Golay (20,8) with soft decisions: over AWGN the soft decoder (the codeword with the least reliability-weighted disagreement) must
// succeed at least as often as the hard decoder at every SNR, and strictly more often at a mid SNR. A fixed seed keeps the run repeatable.
#include "dect2/dmr/dmr_fec.h"
#include <cmath>
#include <cstdio>
#include <random>
using namespace dect2::dmr;
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: " __VA_ARGS__); printf("\n"); fails++; } } while (0)

static const double kPi = 3.14159265358979323846;

// one 20 bit code word (first bit on the air in the top position) for an 8 bit info byte
static unsigned codeWord(unsigned info) { return (info << 12) | golay2008Parity(info); }

static void testNoiseless() {
    for (unsigned i = 0; i < 256; i++) {
        const unsigned w = codeWord(i);
        uint8_t hard[20], rel[20];
        for (int b = 0; b < 20; b++) { hard[b] = (w >> (19 - b)) & 1u; rel[b] = 255; }
        unsigned out = 0xFFFF;
        const int e = golay2008SoftDecode(hard, rel, out);
        CHECK(e == 0 && out == i, "noiseless soft decode of info %u gave %u with %d disagreements", i, out, e);
    }
}

static void testHardFallback() {
    std::mt19937 rng(7);
    for (int t = 0; t < 2000; t++) {
        const unsigned w = rng() & 0xFFFFFu;
        uint8_t hard[20];
        for (int b = 0; b < 20; b++) hard[b] = (w >> (19 - b)) & 1u;
        unsigned a = 0, b2 = 0;
        const int ea = golay2008SoftDecode(hard, nullptr, a);
        const int eb = golay2008Decode(w, b2);
        CHECK(ea == eb && (ea < 0 || a == b2), "hard fallback differs from golay2008Decode on word %05X", w);
    }
}

static void testSweep() {
    const double snrs[] = {-2, -1, 0, 1, 2, 3, 4, 6};
    const int trials = 6000;
    std::mt19937 rng(20260930);
    std::uniform_real_distribution<double> u01(0.0, 1.0);
    auto gauss = [&]() {
        double u1 = u01(rng), u2 = u01(rng);
        if (u1 < 1e-12) u1 = 1e-12;
        return std::sqrt(-2.0 * std::log(u1)) * std::cos(2.0 * kPi * u2);
    };
    printf("%8s %12s %12s\n", "SNR dB", "hard ok", "soft ok");
    double hardAt0 = 0, softAt0 = 0;
    for (double snr : snrs) {
        const double sigma = std::sqrt(0.5 / std::pow(10.0, snr / 10.0));
        int hardOk = 0, softOk = 0;
        for (int t = 0; t < trials; t++) {
            const unsigned info = rng() & 0xFFu;
            const unsigned w = codeWord(info);
            uint8_t hard[20], rel[20];
            unsigned hw = 0;
            for (int b = 0; b < 20; b++) {
                const double s = ((w >> (19 - b)) & 1u) ? 1.0 : -1.0;
                const double r = s + sigma * gauss();
                hard[b] = r > 0 ? 1 : 0;
                const int m = (int)(std::fabs(r) * 128.0);
                rel[b] = (uint8_t)(m > 255 ? 255 : m);
                hw = (hw << 1) | hard[b];
            }
            unsigned h = 0;
            if (golay2008Decode(hw, h) >= 0 && h == info) hardOk++;
            unsigned s8 = 0;
            golay2008SoftDecode(hard, rel, s8);
            if (s8 == info) softOk++;
        }
        printf("%8.1f %11.2f%% %11.2f%%\n", snr, 100.0 * hardOk / trials, 100.0 * softOk / trials);
        CHECK(softOk >= hardOk, "soft decode (%d) worse than hard (%d) at %.1f dB", softOk, hardOk, snr);
        if (snr == 0) { hardAt0 = hardOk; softAt0 = softOk; }
    }
    CHECK(softAt0 > hardAt0, "soft decode not strictly better than hard at 0 dB (%.0f vs %.0f)", softAt0, hardAt0);
}

int main() {
    testNoiseless();
    testHardFallback();
    testSweep();
    if (fails) { printf("%d check(s) failed\n", fails); return 1; }
    printf("OK\n");
    return 0;
}
