// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Pure helpers of the Microtelecom Perseus driver (source_perseus.cpp): the sample format and the attenuator steps. No library, no hardware.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>

namespace dect2 {
namespace native {

// Stream buffer sizes to try, largest first. Each is a whole number of the Perseus's 1020-byte USB packets (170 samples of 6 bytes). libperseus 0.8.2 on
// Linux refuses more than 16320 bytes (libusb's bulk limit, 16 packets) with code -22: the old 36864 failed at every start, the source reopened the radio
// every half second, and each reopen re-initialised it, so the attenuator relays clicked on and off without end (#746, debug dump of 2026-11-30).
constexpr uint32_t kPerseusMaxBulkBytes = 16320;
constexpr uint32_t kPerseusBufTries[] = {16320, 8160, 4080};

// The Perseus delivers 24-bit signed samples, little-endian: 3 bytes I then 3 bytes Q for each complex sample. Output: float I/Q pairs
// scaled so that full scale of the 24-bit value is 1.0. Returns the number of complex samples written (a partial sample at the end is dropped).
inline size_t perseusConvert(const uint8_t* in, size_t bytes, float* out) {
    constexpr float kInv = 1.0f / 8388608.0f;   // 2^23
    const size_t n = bytes / 6;
    for (size_t i = 0; i < n; i++) {
        for (int c = 0; c < 2; c++) {
            const uint8_t* p = in + i * 6 + (size_t)c * 3;
            int32_t v = (int32_t)((uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16));
            if (v & 0x800000) v -= 0x1000000;   // sign extension from 24 bits
            out[2 * i + (size_t)c] = (float)v * kInv;
        }
    }
    return n;
}

// The gain slider (0..30 dB, the top is no attenuation) -> the attenuator step: 0 = 0 dB, 1 = -10 dB, 2 = -20 dB, 3 = -30 dB
inline int perseusAttStep(double gainDb) {
    const double g = std::min(std::max(gainDb, 0.0), 30.0);
    return (int)std::lround((30.0 - g) / 10.0);
}

// The Attenuator setting ("0", "10", "20", "30" dB) -> the attenuator step 0..3; anything else is no attenuation
inline int perseusAttFromOption(const std::string& v) {
    if (v == "10") return 1;
    if (v == "20") return 2;
    if (v == "30") return 3;
    return 0;
}

// What the radio was last told, so a control call is made only when its value changed: the Perseus clicks its relays (the attenuator and the
// preselector filters) on every write, so a retune that carries the same settings again (Auto gain, gain steps, a scan) must write nothing (#746).
// Api needs set_adc(dev, dither, preamp), set_attenuator_n(dev, step) and set_ddc_center_freq(dev, hz, presel), each returning 0 on success.
struct PerseusRegs {
    int att = -1, preamp = -1, dither = -1;   // -1: not yet sent
    bool tuned = false, presel = true;
    double tuneHz = 0;
    // a fresh stream (live false) sends the tune again whatever was sent before; returns the library's code for the tune (0 when nothing was sent)
    template <class Api, class Dev>
    int apply(Api& api, Dev dev, int attStep, int dither_, int preamp_, double hz, bool presel_, bool live) {
        if (dither_ != dither || preamp_ != preamp) {
            if (api.set_adc(dev, dither_, preamp_) == 0) { dither = dither_; preamp = preamp_; }
        }
        if (attStep != att && api.set_attenuator_n(dev, attStep) == 0) att = attStep;
        if (!live) tuned = false;
        if (tuned && hz == tuneHz && presel_ == presel) return 0;
        if (const int r = api.set_ddc_center_freq(dev, hz, presel_ ? 1 : 0); r != 0) return r;
        tuned = true; tuneHz = hz; presel = presel_;
        return 0;
    }
};

} // namespace native
} // namespace dect2
