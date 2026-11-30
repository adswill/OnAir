// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// DMR slot type of a burst read from its 4-level symbols: with noise, the soft decision (burstSlotTypeSoft, used by the receiver where the hard
// Golay decode fails) must give the right colour code and data type at least as often as the hard decode at every noise level, and strictly more
// often at some level. Noiseless bursts must decode exactly.
#include "dect2/dmr/dmr_proto.h"
#include <cmath>
#include <cstdio>
#include <random>
using namespace dect2::dmr;
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: " __VA_ARGS__); printf("\n"); fails++; } } while (0)

static const double kPi = 3.14159265358979323846;

// the bits of a burst after slicing the symbols the way the receiver does (+3 +1 -1 -3 thresholds at -2, 0, +2)
static Bits sliceBurst(const float* z) {
    Bits b;
    b.reserve(264);
    for (int j = 0; j < 132; j++) {
        const int h = z[j] >= 2.f ? 3 : z[j] >= 0.f ? 1 : z[j] >= -2.f ? -1 : -3;
        const unsigned d = symbolToDibit(h);
        b.push_back((uint8_t)(d >> 1));
        b.push_back((uint8_t)(d & 1));
    }
    return b;
}

int main() {
    std::mt19937 rng(20261130);
    std::uniform_real_distribution<double> u01(0.0, 1.0);
    auto gauss = [&]() {
        double u1 = u01(rng), u2 = u01(rng);
        if (u1 < 1e-12) u1 = 1e-12;
        return std::sqrt(-2.0 * std::log(u1)) * std::cos(2.0 * kPi * u2);
    };
    const double sigmas[] = {0.0, 0.8, 1.0, 1.2, 1.4};
    const int trials = 3000;
    bool strictlyBetter = false;
    printf("%8s %12s %12s\n", "sigma", "hard ok", "soft ok");
    for (double sigma : sigmas) {
        int hardOk = 0, softOk = 0;
        for (int t = 0; t < trials; t++) {
            const int cc = (int)(rng() & 15u), dt = (int)(rng() & 15u);
            Bits payload(196);
            for (auto& bit : payload) bit = (uint8_t)(rng() & 1u);
            const Bits burst = makeDataBurst(cc, dt, payload, -1);
            CHECK(burst.size() == 264, "burst of %zu bits", burst.size());
            float z[132];
            for (int j = 0; j < 132; j++) {
                const int sym = dibitToSymbol((burst[2 * j] << 1) | burst[2 * j + 1]);
                z[j] = (float)sym + (float)(sigma * gauss());
            }
            const Bits rx = sliceBurst(z);
            const SlotTypeInfo h = burstSlotType(rx);
            const SlotTypeInfo s = burstSlotTypeSoft(rx, z);
            if (h.ok && h.cc == cc && h.dt == dt) hardOk++;
            if (s.ok && s.cc == cc && s.dt == dt) softOk++;
        }
        printf("%8.2f %11.2f%% %11.2f%%\n", sigma, 100.0 * hardOk / trials, 100.0 * softOk / trials);
        if (softOk > hardOk) strictlyBetter = true;
        CHECK(softOk >= hardOk, "soft slot type (%d) worse than hard (%d) at sigma %.2f", softOk, hardOk, sigma);
        if (sigma == 0.0) CHECK(hardOk == trials, "noiseless bursts: %d of %d slot types decoded", hardOk, trials);
    }
    CHECK(strictlyBetter, "soft slot type never strictly better than hard");
    if (fails) { printf("%d check(s) failed\n", fails); return 1; }
    printf("OK\n");
    return 0;
}
