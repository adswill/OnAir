// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// P25 Phase 1 simulcast test signal, CQPSK (the linear simulcast modulation). Test-signal generation only: nothing is transmitted.
//
// The dibit stream of the C4FM transmission is mapped to pi/4-DQPSK: each dibit is a phase step of +45 (00), +135 (01), -45 (10) or
// -135 (11) degrees, the same Gray table as the C4FM levels. Symbols run at 4800 baud, shaped by a root raised cosine (roll-off 0.2),
// as complex baseband at the generator's sample rate (any rate; the symbol period is rounded to a whole number of samples).
//
// p25CqpskModulate  C4FM symbol levels (-3 -1 +1 +3, as p25TxSymbols gives them) -> CQPSK baseband.
// p25TwoPathChannel a two-path delay-spread channel (direct path plus one delayed copy) and white noise, for simulcast tests.
#pragma once
#include "dect2/common/ring.h"
#include "dect2/dsp/gen_util.h"
#include <cmath>
#include <cstdint>
#include <random>
#include <vector>

namespace dect2 {

// Root raised cosine impulse response at time t (in symbol periods), roll-off a
inline double p25Rrc(double t, double a) {
    const double pi = dect2::math::kPi;
    if (std::fabs(t) < 1e-9) return 1.0 - a + 4 * a / pi;
    if (std::fabs(std::fabs(t) - 1 / (4 * a)) < 1e-9)
        return a / std::sqrt(2.0) * ((1 + 2 / pi) * std::sin(pi / (4 * a)) + (1 - 2 / pi) * std::cos(pi / (4 * a)));
    return (std::sin(pi * t * (1 - a)) + 4 * a * t * std::cos(pi * t * (1 + a))) / (pi * t * (1 - 16 * a * a * t * t));
}

// The RRC pulse sampled at `sps` samples per symbol, from -span to +span symbols (2 * span * sps + 1 taps)
inline std::vector<double> p25RrcTaps(int sps, double a, int span) {
    std::vector<double> g((size_t)(2 * span * sps + 1));
    for (int k = -span * sps; k <= span * sps; k++) g[(size_t)(k + span * sps)] = p25Rrc((double)k / sps, a);
    return g;
}

// CQPSK baseband of the C4FM levels `levels` (one per symbol, -3 -1 +1 +3). Symbol k sits at sample (k + span) * sps of the output,
// which has (N + 2 * span) * sps samples. The phase starts at 0 and advances by the dibit's step at every symbol, so a differential
// detector (phase of symbol k minus phase of symbol k - 1) returns the dibit of symbol k. amp scales the unit-circle symbols.
inline std::vector<cf32> p25CqpskModulate(const std::vector<int8_t>& levels, double rate, double amp = 1.0, double alpha = 0.2, int span = 6) {
    int sps = (int)std::lround(rate / 4800.0);
    if (sps < 1) sps = 1;
    const size_t N = levels.size();
    const std::vector<double> g = p25RrcTaps(sps, alpha, span);
    std::vector<cf32> y((N + 2 * (size_t)span) * (size_t)sps, cf32(0.f, 0.f));
    // unit phasors in units of pi/4: index 0..7
    static const cf32 phasor[8] = {{1, 0}, {0.70710678f, 0.70710678f}, {0, 1}, {-0.70710678f, 0.70710678f},
                                   {-1, 0}, {-0.70710678f, -0.70710678f}, {0, -1}, {0.70710678f, -0.70710678f}};
    int ph = 0;
    for (size_t k = 0; k < N; k++) {
        ph = (ph + levels[k]) & 7;   // the C4FM level of a dibit is its phase step in units of pi/4 (01 +3, 00 +1, 10 -1, 11 -3)
        const cf32 s = phasor[ph] * (float)amp;
        const size_t c = (k + (size_t)span) * (size_t)sps;
        for (size_t j = 0; j < g.size(); j++) {
            const size_t idx = c + j - (size_t)(span * sps);
            y[idx] += s * (float)g[j];
        }
    }
    return y;
}

// Two-path channel: y[n] = x[n] + a * x[n - d], with d = round(delayUs * 1e-6 * rate) and a = 10^(relDb / 20) (the delayed copy's level
// relative to the direct path, normally negative), then white Gaussian noise with `noiseSigma` per real component (0: none).
inline std::vector<cf32> p25TwoPathChannel(const std::vector<cf32>& x, double rate, double delayUs, double relDb, double noiseSigma = 0.0, uint32_t seed = 1) {
    const size_t d = (size_t)std::lround(delayUs * 1e-6 * rate);
    const float a = (float)std::pow(10.0, relDb / 20.0);
    std::vector<cf32> y(x.size());
    for (size_t n = 0; n < x.size(); n++) y[n] = x[n] + (n >= d ? a * x[n - d] : cf32(0.f, 0.f));
    if (noiseSigma > 0) {
        std::mt19937 rng(seed);
        dect2::genutil::PortableNormal nd((float)noiseSigma);
        for (auto& v : y) v += cf32(nd(rng), nd(rng));
    }
    return y;
}

} // namespace dect2
