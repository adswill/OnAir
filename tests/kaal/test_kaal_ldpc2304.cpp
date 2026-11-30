// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// KAAL v5 QC-LDPC family (n = 2304, Z = 96, rates 1/2, 2/3, 3/4, 5/6): encode and decode at all four rates, noiseless round trip,
// zero errors well above threshold, and a measured FER/BER table on BPSK over AWGN (Eb/N0, rate-adjusted noise).
#include "dect2/kaal/kaal_fec.h"
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>
using namespace dect2::kaal;
#include "../common/test_util.h"

namespace {
struct Gauss {
    std::mt19937 rng;
    explicit Gauss(uint32_t seed) : rng(seed) {}
    double uni() { return (rng() + 0.5) / 4294967296.0; }
    double gauss() { return std::sqrt(-2.0 * std::log(uni())) * std::cos(6.283185307179586 * uni()); }
};

struct Point {
    double ber;
    double fer;
    int frames;
};

// One Eb/N0 point: random information words, BPSK (bit 0 -> +1) over AWGN, sigma^2 = 1 / (2 R Eb/N0).
Point run(Ldpc2304Rate rate, double ebn0Db, int frames, uint32_t seed) {
    const int k = ldpc2304K(rate);
    const double R = (double)k / kLdpc2304N;
    const double sigma2 = 1.0 / (2.0 * R * std::pow(10.0, ebn0Db / 10.0));
    const double sigma = std::sqrt(sigma2);
    Gauss g(seed);
    std::vector<uint8_t> info(k), cw(kLdpc2304N), dec(k);
    std::vector<float> llr(kLdpc2304N);
    long bitErr = 0, frameErr = 0;
    for (int f = 0; f < frames; f++) {
        for (int j = 0; j < k; j++) info[j] = (uint8_t)(g.uni() < 0.5);
        ldpc2304Encode(rate, info.data(), cw.data());
        for (int v = 0; v < kLdpc2304N; v++) {
            const double x = cw[v] ? -1.0 : 1.0;
            llr[v] = (float)(2.0 * (x + sigma * g.gauss()) / sigma2);
        }
        ldpc2304Decode(rate, llr.data(), dec.data());
        int e = 0;
        for (int j = 0; j < k; j++) e += dec[j] != info[j];
        bitErr += e;
        frameErr += e > 0;
    }
    return {(double)bitErr / ((double)frames * k), (double)frameErr / frames, frames};
}
}  // namespace

int main() {
    // 1. encode/decode at all four rates: a noiseless codeword decodes to its information word, and the parity checks hold after encoding
    const Ldpc2304Rate rates[4] = {Ldpc2304Rate::R12, Ldpc2304Rate::R23, Ldpc2304Rate::R34, Ldpc2304Rate::R56};
    const char* names[4] = {"1/2", "2/3", "3/4", "5/6"};
    const int kExpectK[4] = {1152, 1536, 1728, 1920};
    for (int r = 0; r < 4; r++) {
        const int k = ldpc2304K(rates[r]);
        CHECK(k == kExpectK[r], "rate %s: K = %d, expected %d", names[r], k, kExpectK[r]);
        Gauss g(100 + r);
        std::vector<uint8_t> info(k), cw(kLdpc2304N), dec(k);
        std::vector<float> llr(kLdpc2304N);
        for (int t = 0; t < 4; t++) {
            for (int j = 0; j < k; j++) info[j] = (uint8_t)(g.uni() < 0.5);
            ldpc2304Encode(rates[r], info.data(), cw.data());
            for (int j = 0; j < k; j++) CHECK(cw[j] == info[j], "rate %s: not systematic at bit %d", names[r], j);
            for (int v = 0; v < kLdpc2304N; v++) llr[v] = cw[v] ? -8.f : 8.f;
            const bool ok = ldpc2304Decode(rates[r], llr.data(), dec.data());
            CHECK(ok, "rate %s: noiseless codeword fails the parity checks", names[r]);
            int e = 0;
            for (int j = 0; j < k; j++) e += dec[j] != info[j];
            CHECK(e == 0, "rate %s: noiseless decode has %d bit errors", names[r], e);
        }
    }

    // 2. zero frame errors well above threshold (Eb/N0 chosen per rate, 200 frames each)
    const double clean[4] = {4.0, 5.0, 6.0, 8.0};
    for (int r = 0; r < 4; r++) {
        const Point p = run(rates[r], clean[r], 200, 200 + r);
        printf("zero-error check rate %s at %.1f dB: %d frames, FER %.4f\n", names[r], clean[r], p.frames, p.fer);
        CHECK(p.fer == 0.0, "rate %s: %.4f FER at %.1f dB, expected 0", names[r], p.fer, clean[r]);
    }

    // 3. measured table (BPSK over AWGN, layered min-sum alpha 0.9, 50 iterations)
    struct Row {
        int r;
        double ebn0[4];
        int n;
    };
    const Row table[4] = {{0, {1.5, 2.0, 2.5, 3.0}, 400}, {1, {2.5, 3.0, 4.0, 5.0}, 400}, {2, {3.0, 4.0, 5.0, 6.0}, 400},
                          {3, {5.0, 6.0, 7.0, 8.0}, 400}};
    printf("rate  Eb/N0(dB)  frames  BER        FER\n");
    for (const Row& row : table)
        for (double e : row.ebn0) {
            const Point p = run(rates[row.r], e, row.n, 300 + row.r);
            printf("%-5s %8.2f  %6d  %.3e  %.3e\n", names[row.r], e, p.frames, p.ber, p.fer);
        }

    // 4. the rate-1/2 FER target: below 1e-2 at 2.5 dB (1000 frames, one point)
    const Point half = run(Ldpc2304Rate::R12, 2.5, 1000, 999);
    printf("rate 1/2 at 2.5 dB, 1000 frames: FER %.4f (%.0f frame errors)\n", half.fer, half.fer * 1000);
    CHECK(half.fer < 1e-2, "rate 1/2 FER %.4f at 2.5 dB, expected < 1e-2", half.fer);

    return testSummary("kaal_ldpc2304");
}
