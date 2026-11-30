// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Yaesu Fusion soft-decision Viterbi: the FICH and DCH decoded from soft dibit levels against the hard decisions of the same noisy frames.
#include "dect2/fusion/fusion_proto.h"
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>
using namespace dect2::fusion;
#include "../common/test_util.h"

namespace {
int sliceHard(double z) { return z >= 2 ? 3 : z >= 0 ? 1 : z >= -2 ? -1 : -3; }
}

int main() {
    // a clean soft input decodes exactly, and the soft decoder agrees with the hard one on hard values
    std::mt19937 rng0(3);
    std::vector<uint8_t> in(60);
    for (size_t i = 0; i < 56; i++) in[i] = (uint8_t)(rng0() & 1);
    std::vector<uint8_t> coded = convEncode(in);
    std::vector<float> soft(coded.size());
    for (size_t i = 0; i < coded.size(); i++) soft[i] = coded[i] ? 1.f : -1.f;
    int err = -1;
    const std::vector<uint8_t> dec = convDecodeSoft(soft, err);
    CHECK(dec == in && err == 0, "clean soft decode (errors %d)", err);
    std::vector<uint8_t> hardDec = convDecode(coded, err);
    std::vector<uint8_t> softDec = convDecodeSoft(soft, err);
    CHECK(hardDec == softDec, "soft and hard agree on hard values");

    // frame success over AWGN: the same noisy levels go to both decoders (the level energy is 5, so the SNR is 5 / sigma^2)
    const int kTrials = 200, kSnrLo = -2, kSnrHi = 16;
    int mid = 0, midBetter = 0, bad = 0;
    printf("snr_db  hard_ok  soft_ok  (of %d frames)\n", kTrials);
    for (int snr = kSnrLo; snr <= kSnrHi; snr++) {
        const double sigma = std::sqrt(5.0 / std::pow(10.0, snr / 10.0));
        int okHard = 0, okSoft = 0;
        for (int t = 0; t < kTrials; t++) {
            std::mt19937 rng((uint32_t)(1000 * (snr - kSnrLo) + t + 1));
            std::normal_distribution<double> gauss(0.0, sigma);
            FrameContent tx;
            tx.fich.fi = 1; tx.fich.dt = 1;
            tx.units.assign(2, std::vector<uint8_t>(20));
            for (auto& u : tx.units) for (auto& byte : u) byte = (uint8_t)rng();
            std::vector<uint8_t> bits;
            CHECK(buildFrameBits(tx, bits) && bits.size() == (size_t)kFrameBits, "frame built");
            std::vector<uint8_t> hard((size_t)kFrameBits);
            float sf[kFrameBits];
            for (int i = 0; i < kFrameDibits; i++) {
                const int dib = bits[(size_t)(2 * i)] * 2 + bits[(size_t)(2 * i + 1)];
                const double x = dibitLevel(dib) + gauss(rng);
                const int dh = levelDibit(sliceHard(x));
                hard[(size_t)(2 * i)] = (uint8_t)(dh >> 1);
                hard[(size_t)(2 * i + 1)] = (uint8_t)(dh & 1);
                sf[2 * i] = (float)std::max(-3.0, std::min(3.0, -x));
                sf[2 * i + 1] = (float)std::max(-3.0, std::min(3.0, std::fabs(x) - 2.0));
            }
            auto ok = [&](const FrameContent& c) {
                return c.fichOk && c.units.size() == 2 && c.unitOk[0] && c.unitOk[1] && c.units[0] == tx.units[0] && c.units[1] == tx.units[1];
            };
            FrameContent rh, rs;
            parseFrameBits(hard.data(), rh);
            parseFrameBits(hard.data(), rs, sf);
            okHard += ok(rh);
            okSoft += ok(rs);
        }
        printf("%6d  %7d  %7d\n", snr, okHard, okSoft);
        if (okSoft < okHard) bad++;
        if (okHard >= kTrials / 10 && okHard <= kTrials * 9 / 10) {
            mid++;
            if (okSoft > okHard) midBetter++;
        }
    }
    CHECK(bad == 0, "soft below hard at %d SNR points", bad);
    CHECK(mid > 0, "no SNR point where the hard decoder is between 10 and 90 percent");
    CHECK(midBetter > 0, "soft never better than hard at a mid SNR (%d points)", mid);
    return testSummary("fusion_softvit");
}
