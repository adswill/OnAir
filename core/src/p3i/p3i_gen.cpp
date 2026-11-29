// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors
#include "dect2/p3i/p3i_gen.h"
#include <cmath>
#include <random>

namespace dect2 {

std::vector<cf32> p3iBurst(const P3iTx& tx, double rate, double clockPpm) {
    std::vector<uint8_t> by(10, 0xAA);
    by.push_back(p3i::kSync0); by.push_back(p3i::kSync1);
    uint8_t f[p3i::kAfterSync];
    if (!tx.rawFrame.empty()) { for (int i = 0; i < p3i::kAfterSync; i++) f[i] = i < (int)tx.rawFrame.size() ? tx.rawFrame[i] : 0; }
    else p3i::buildFrame(tx.pkt, f);
    if (tx.badCrc) f[p3i::kAfterSync - 1] ^= 0x10;
    for (uint8_t b : f) by.push_back(b);
    std::vector<int> bits;
    for (uint8_t b : by) for (int k = 7; k >= 0; k--) bits.push_back((b >> k) & 1);
    const double bitRate = p3i::kBitRate * (1.0 + clockPpm * 1e-6);
    const double spb = rate / bitRate;
    const size_t pad = (size_t)(spb * 3);
    const size_t n = (size_t)(spb * bits.size()) + 2 * pad;
    // NRZ -> Gaussian-like smoothing (two cascaded one-bit boxcars approximate BT 0.5 closely enough)
    std::vector<float> nrz(n, 0.f), a(n), b(n);
    for (size_t i = 0; i < n; i++) {
        const double pos = ((double)i - (double)pad) / spb;
        const long k = (long)std::floor(pos);
        nrz[i] = (k >= 0 && k < (long)bits.size()) ? (bits[k] ? 1.f : -1.f) : 0.f;
    }
    const int w = std::max(1, (int)std::lround(spb * 0.6));
    auto box = [&](const std::vector<float>& s, std::vector<float>& d) {
        double acc = 0;
        for (size_t i = 0; i < n; i++) {
            acc += s[i]; if (i >= (size_t)w) acc -= s[i - w];
            d[i] = (float)(acc / w);
        }
    };
    box(nrz, a); box(a, b);
    const double g = std::pow(10.0, tx.gainDb / 20.0);
    std::vector<cf32> y(n);
    double ph = 0;
    for (size_t i = 0; i < n; i++) {
        ph += 2.0 * M_PI * (p3i::kDeviationHz * b[i] + tx.cfoHz) / rate;
        y[i] = cf32((float)(g * std::cos(ph)), (float)(g * std::sin(ph)));
    }
    return y;
}

std::vector<cf32> p3iScene(double rate, double durationSec, const std::vector<P3iTx>& txs, double snrDb, double clockPpm, unsigned seed) {
    const size_t N = (size_t)(rate * durationSec);
    std::vector<cf32> x(N, cf32(0.f, 0.f));
    for (const P3iTx& tx : txs) {
        const std::vector<cf32> b = p3iBurst(tx, rate, clockPpm);
        const size_t s0 = (size_t)(tx.timeSec * rate);
        for (size_t i = 0; i < b.size() && s0 + i < N; i++) x[s0 + i] += b[i];
    }
    if (snrDb > -100) {
        std::mt19937 rng(seed);
        std::normal_distribution<float> nd(0.f, 1.f);
        const double var = std::pow(10.0, -snrDb / 10.0) * rate / 50000.0;
        const float sg = (float)std::sqrt(var / 2.0);
        for (cf32& v : x) v += cf32(nd(rng) * sg, nd(rng) * sg);
    }
    return x;
}

} // namespace dect2
