// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors
#include "dect2/fastscan/preroll_feed.h"
#include <cstdio>
using namespace dect2::fastscan;
static int gFail = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); gFail++; } } while (0)
int main() {
    // a tone 500 kHz above the centre at 2.4 Msps becomes DC at 240 ksps
    const double in = 2.4e6, off = 500e3, out = 240e3;
    std::vector<std::complex<float>> x(24000);
    for (size_t i = 0; i < x.size(); i++) { const double p = 2 * M_PI * off * (double)i / in; x[i] = {(float)std::cos(p), (float)std::sin(p)}; }
    const auto y = prerollForDecoder(x, in, off, out);
    CHECK(y.size() == 2400);
    double drift = 0;
    for (size_t i = 10; i < y.size(); i++) drift = std::max(drift, (double)std::abs(y[i] - y[10]));
    CHECK(drift < 0.05 && std::abs(y[10]) > 0.9);
    // up-sampling keeps the length ratio
    const auto z = prerollForDecoder(y, out, 0, 480e3);
    CHECK(z.size() == 4800);
    CHECK(prerollForDecoder({}, in, 0, out).empty());
    printf(gFail ? "preroll_feed: %d FAILED\n" : "preroll_feed: all passed\n", gFail);
    return gFail ? 1 : 0;
}
