// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The constellation plot's pure helpers of the modulation quality (MER) meter: the ideal points of BPSK, QPSK and 8-PSK (count, angles, unit amplitude),
// no points for other orders, and the newest 2000 symbols kept. Simulated numbers only.
#include "dect2/x40/mer_const.h"
#include <cmath>
#include <cstdio>
using namespace dect2::x40;
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

int main() {
    // 1. the point counts of the measured orders, and nothing for the rest (16-QAM and 64-QAM are not measured)
    CHECK(merIdealPsk(2).size() == 2, "BPSK has %zu points", merIdealPsk(2).size());
    CHECK(merIdealPsk(4).size() == 4, "QPSK has %zu points", merIdealPsk(4).size());
    CHECK(merIdealPsk(8).size() == 8, "8-PSK has %zu points", merIdealPsk(8).size());
    CHECK(merIdealPsk(0).empty() && merIdealPsk(1).empty() && merIdealPsk(3).empty(), "odd orders must give no points");
    CHECK(merIdealPsk(16).empty() && merIdealPsk(64).empty(), "QAM orders must give no points here");

    // 2. BPSK on the real axis; QPSK at 0, 90, 180 and 270 degrees; 8-PSK every 45 degrees from 0
    {
        const auto b = merIdealPsk(2);
        CHECK(std::fabs(b[0].real() - 1) < 1e-6 && std::fabs(b[0].imag()) < 1e-6, "BPSK point 0 is (%.3f, %.3f)", b[0].real(), b[0].imag());
        CHECK(std::fabs(b[1].real() + 1) < 1e-6 && std::fabs(b[1].imag()) < 1e-6, "BPSK point 1 is (%.3f, %.3f)", b[1].real(), b[1].imag());
        const auto q = merIdealPsk(4);
        const float wantQ[4][2] = {{1, 0}, {0, 1}, {-1, 0}, {0, -1}};
        for (int k = 0; k < 4; k++)
            CHECK(std::fabs(q[k].real() - wantQ[k][0]) < 1e-5 && std::fabs(q[k].imag() - wantQ[k][1]) < 1e-5, "QPSK point %d is (%.4f, %.4f)", k, q[k].real(), q[k].imag());
        const auto e = merIdealPsk(8);
        for (int k = 0; k < 8; k++) {
            const double a = 2 * 3.14159265358979323846 * k / 8;
            CHECK(std::fabs(e[k].real() - (float)std::cos(a)) < 1e-5 && std::fabs(e[k].imag() - (float)std::sin(a)) < 1e-5, "8-PSK point %d off the circle", k);
            CHECK(std::fabs(std::abs(e[k]) - 1) < 1e-5, "8-PSK point %d has |z| = %.6f", k, std::abs(e[k]));
        }
    }

    // 3. the symbol ring: the newest n kept in order; a shorter list comes back whole
    {
        std::vector<std::complex<float>> v;
        for (int i = 0; i < 2500; i++) v.emplace_back((float)i, 0.f);
        const auto k = merLastSymbols(v, kMerSymbols);
        CHECK(k.size() == 2000, "kept %zu symbols, want 2000", k.size());
        CHECK(k.front().real() == 500.f && k.back().real() == 2499.f, "kept %.0f .. %.0f, want 500 .. 2499", k.front().real(), k.back().real());
        const auto all = merLastSymbols(std::vector<std::complex<float>>(7, {1.f, 2.f}), kMerSymbols);
        CHECK(all.size() == 7, "a short list gave %zu points, want 7", all.size());
        CHECK(merLastSymbols({}, kMerSymbols).empty(), "an empty list must stay empty");
    }

    if (fails) { printf("%d failure(s)\n", fails); return 1; }
    printf("merconst: all checks passed\n");
    return 0;
}
