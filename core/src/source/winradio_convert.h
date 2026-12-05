// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Pure helpers of the WiNRADiO drivers (source_winradio.cpp), kept apart so a test can run them without a radio or a library.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace dect2 { namespace native { namespace winradio {
constexpr double kPi = 3.14159265358979323846;

// I and Q as signed little-endian 16 or 32 bits (the DDC1 stream of the G33, G39 and G69 families) to float with 1.0 as full scale. Other widths: false.
inline bool convertIq(const void* buf, size_t n, uint32_t bits, std::vector<std::complex<float>>& out) {
    if (!buf || (bits != 16 && bits != 32)) return false;
    out.resize(n);
    float* o = reinterpret_cast<float*>(out.data());
    if (bits == 16) {
        const uint8_t* p = static_cast<const uint8_t*>(buf);
        for (size_t i = 0; i < 2 * n; i++) { int16_t v; std::memcpy(&v, p + 2 * i, 2); o[i] = (float)v * (1.f / 32768.f); }
    } else {
        const uint8_t* p = static_cast<const uint8_t*>(buf);
        for (size_t i = 0; i < 2 * n; i++) { int32_t v; std::memcpy(&v, p + 4 * i, 4); o[i] = (float)((double)v * (1.0 / 2147483648.0)); }
    }
    return true;
}

// The attenuator step for a gain slider (gain at maxGainDb is no attenuation): steps of stepDb from 0 to maxGainDb, returned in dB.
inline uint32_t attenuatorDb(double gainDb, double maxGainDb, double stepDb) {
    const double g = std::clamp(gainDb, 0.0, maxGainDb);
    const long steps = std::lround((maxGainDb - g) / stepDb);
    return (uint32_t)(std::clamp(steps, 0L, (long)std::lround(maxGainDb / stepDb)) * (long)stepDb);
}

// The smallest rate that is at least `want` (the largest when none is); -1 when the list has no usable entry.
inline int pickRate(const std::vector<uint32_t>& rates, double want) {
    int pick = -1;
    for (size_t i = 0; i < rates.size(); i++)
        if (rates[i] && rates[i] >= want * 0.999 && (pick < 0 || rates[i] < rates[(size_t)pick])) pick = (int)i;
    if (pick < 0) for (size_t i = 0; i < rates.size(); i++) if (rates[i] && (pick < 0 || rates[i] > rates[(size_t)pick])) pick = (int)i;
    return pick;
}

// Front end and DDC1 offset for a wanted frequency: the front end is set to a multiple of `step` and the DDC1 takes the rest. At or below `hfMax`
// the front end is 0 (the direct-sampling HF range) and the DDC1 carries the whole frequency.
inline void splitFrequency(double hz, uint64_t hfMax, uint32_t step, uint64_t& frontEnd, int32_t& ddc) {
    if (step == 0) step = 1;
    if (hz <= (double)hfMax) { frontEnd = 0; ddc = (int32_t)std::llround(hz); return; }
    frontEnd = (uint64_t)std::llround(hz / step) * step;
    ddc = (int32_t)std::llround(hz - (double)frontEnd);
}

// G305: the 16-bit IF codec samples (real, at the radio's second IF) to complex baseband: a mix by -ifHz and a 4-tap moving average. `phase` and
// `hist` (the last three mixed samples) run on between calls, so the output does not depend on how the stream is cut into blocks. A negative ifHz
// means an inverted spectrum.
using IfHist = std::array<std::complex<float>, 3>;
inline void ifToIq(const int16_t* x, size_t n, double ifHz, double fs, double& phase, IfHist& hist, std::vector<std::complex<float>>& out) {
    const double w = 2.0 * kPi * std::fabs(ifHz) / fs;
    const float sgn = ifHz < 0 ? -1.f : 1.f;
    std::vector<std::complex<float>> m(n + 3);
    for (size_t i = 0; i < 3; i++) m[i] = hist[i];
    for (size_t i = 0; i < n; i++) {
        const float v = (float)x[i] * (1.f / 32768.f) * 2.f;
        m[i + 3] = std::complex<float>(v * (float)std::cos(phase), -sgn * v * (float)std::sin(phase));
        phase += w;
        if (phase > 2.0 * kPi) phase -= 2.0 * kPi;
    }
    out.resize(n);
    for (size_t i = 0; i < n; i++) out[i] = (m[i + 3] + m[i + 2] + m[i + 1] + m[i]) * 0.25f;
    for (size_t i = 0; i < 3; i++) hist[i] = m[n + i];
}

} } }
