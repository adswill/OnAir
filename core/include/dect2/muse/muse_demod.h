// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// MUSE FM demodulator: real RF (62.5 Msps, carrier 12.5 MHz) or complex IQ -> baseband waveform on the 0..255 scale (112 * f / deviation + 128),
// band-limited by a 9.8 MHz low-pass and the receive half of a root-raised-cosine (0.1) pair. Streaming; output is not yet timed to the symbols.
#pragma once
#include <complex>
#include <memory>
#include <vector>

namespace dect2::muse {

class MuseDemod {
public:
    enum class Input { Rf, Iq };
    // Rf: fs = input rate (62.5e6), mixed by carrierHz and decimated by 2. Iq: no mix and no decimation, devHz is the deviation that maps to 112 levels.
    MuseDemod(Input kind, double fs, double devHz = 1.9e6, double carrierHz = 12.5e6);
    ~MuseDemod();
    double outRate() const;
    // Output sample m describes the input at time (m - delay()) / outRate() (filter and discriminator latency, in output samples).
    double delay() const;
    void process(const float* rf, size_t n, std::vector<float>& out);                       // Input::Rf, appends to out
    void process(const std::complex<float>* iq, size_t n, std::vector<float>& out);         // Input::Iq, appends to out
private:
    struct Impl;
    std::unique_ptr<Impl> d_;
};

} // namespace dect2::muse
