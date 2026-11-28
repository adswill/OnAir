// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// CATS LDPC (#643): packets with bit errors decode after soft LDPC where the hard-decision path rejects them.
// 1. decodeSoft corrects bit errors injected into the body of every code size (noisy soft values).
// 2. SNR sweep over the radio loopback: decode rate of the hard-decision path (soft = false) against the LDPC path.
#include "dect2/cats/cats.h"
#include <cmath>
#include <cstdio>
#include <random>
using namespace dect2::cats;
#include "../common/test_util.h"

static std::vector<uint8_t> build(const std::string& comment) {
    Builder b;
    b.addId("EB1ABC", 11, 7);
    b.addTime(1767225600ull);
    b.addGps(52.25, -1.5, 30123.0, 5, 90.0, 12.5);
    if (!comment.empty()) b.addComment(comment);
    return b.semi;
}

int main() {
    std::mt19937 rng(11);
    std::normal_distribution<float> nd(0.f, 1.f);

    // soft symbols with 2.5 % of the bits wrong and the rest noisy: every code size must come back
    for (size_t n : {0u, 20u, 60u, 200u, 700u, 1500u}) {
        std::string c; for (size_t i = 0; i < n; i++) c += (char)('a' + i % 26);
        const std::vector<uint8_t> body = encodeBody(build(c));
        std::vector<float> x(16, 1.f);
        const size_t L = body.size();
        for (int b = 0; b < 16; b++) x[(size_t)b] = (((L >> ((b / 8) * 8 + (7 - b % 8))) & 1) ? 1.f : -1.f);
        int flips = 0;
        for (size_t i = 0; i < L * 8; i++) {
            const bool bit = (body[i / 8] >> (7 - i % 8)) & 1;
            float v = (bit ? 1.f : -1.f) + 0.45f * nd(rng);
            if (rng() % 40 == 0) { v = -v; flips++; }
            x.push_back(v);
        }
        Packet p;
        Packet q;
        const bool hard = decodeBody(body, q);
        CHECK(hard, "comment %zu: clean body decodes by hard decision", n);
        const bool ok = decodeSoft(x.data(), x.size(), p);
        CHECK(ok && p.hasGps && p.comment == c && p.callsign == "EB1ABC", "comment %zu: soft LDPC decode with %d flipped bits (%s)", n, flips, ok ? "ok" : "failed");
    }

    // sweep: 40 packets per SNR, random timing; hard-decision path against the LDPC path
    const double fs = 48000;
    const std::string c = "Balloon flight 4, 30 km, all fine";
    const std::vector<uint8_t> frame = encodeFrame(build(c));
    const auto iq = modulate(frame, fs, 1200);
    bool window = false;
    double bestHard = 0, bestSoft = 0, bestSnr = 0;
    printf("  snr  hard  ldpc\n");
    for (double snr = 14; snr >= 0; snr -= 1.0) {
        int okHard = 0, okSoft = 0;
        const int N = 40;
        const float sg = (float)std::sqrt(std::pow(10.0, -snr / 10.0) / 2.0);
        for (int t = 0; t < N; t++) {
            std::vector<std::complex<float>> cap(2000 + rng() % 1000, {0.f, 0.f});
            cap.insert(cap.end(), iq.begin(), iq.end());
            for (auto& v : cap) v += std::complex<float>(sg * nd(rng), sg * nd(rng));
            auto good = [&](const std::vector<Packet>& pk) { return pk.size() == 1 && pk[0].comment == c && pk[0].hasGps && std::fabs(pk[0].lat - 52.25) < 1e-6; };
            if (good(demodulate(cap, fs, false))) okHard++;
            if (good(demodulate(cap, fs, true))) okSoft++;
        }
        const double rh = (double)okHard / N, rs = (double)okSoft / N;
        printf("  %4.1f  %.2f  %.2f\n", snr, rh, rs);
        CHECK(rs + 0.15 >= rh, "snr %.1f: LDPC path %.2f not worse than hard %.2f", snr, rs, rh);
        if (rh < 0.5 && rs >= 0.95 && !window) { window = true; bestHard = rh; bestSoft = rs; bestSnr = snr; }
    }
    CHECK(window, "an SNR where the hard-decision path decodes under 50 %% and the LDPC path 95 %% or more");
    if (window) printf("  at %.1f dB: hard %.0f %%, ldpc %.0f %%\n", bestSnr, bestHard * 100, bestSoft * 100);
    return testSummary("cats_ldpc");
}
