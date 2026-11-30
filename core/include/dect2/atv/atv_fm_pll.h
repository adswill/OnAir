// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Analogue TV FM sound, weak signals: a second-order phase-locked loop as the FM demodulator, an alternative to the discriminator
// (atv_front.cpp, AtvSound::setPll; off by default). The loop locks the carrier phase and its control is the instantaneous frequency,
// in Hz like the discriminator, so the rest of the sound chain (de-emphasis, gate, low-pass) is the same.
// Loop: proportional-integral with damping 0.707 and natural frequency loopHz (about the audio band, 10 kHz: a wider loop follows the noise). Discrete form:
// the phase error e = arg(z e^-j phi), the frequency w = kp e + ki sum(e) in radians a sample, and phi advances by w.
#pragma once
#include <cmath>
#include <cstddef>

namespace dect2 {

class AtvFmPll {
public:
    // fs: the sample rate of the input (the FM discriminator rate); loopHz: natural frequency of the loop
    void configure(double fs, double loopHz = 10e3) {
        const double pi = 3.14159265358979323846;
        fs_ = fs;
        // poles of the sampled loop z^2 + (kp-2) z + (1-kp+ki) at r e^{+-j th}: r = exp(-zeta wn), th = wn sqrt(1-zeta^2), wn in radians a sample
        const double zeta = 0.707;
        const double wn = 2 * pi * loopHz / fs;
        const double r = std::exp(-zeta * wn), th = wn * std::sqrt(1 - zeta * zeta);
        kp_ = 2 - 2 * r * std::cos(th);
        ki_ = r * r - 1 + kp_;
        reset();
    }
    void reset() { phi_ = 0; integ_ = 0; }
    // ii, qq: the complex baseband at the input rate (n samples); out[j] = the instantaneous frequency in Hz, full deviation on the discriminator scale
    void process(const float* ii, const float* qq, size_t n, float* out) {
        const double pi = 3.14159265358979323846;
        for (size_t j = 0; j < n; j++) {
            const double c = std::cos(phi_), s = std::sin(phi_);
            // z e^-j phi: its argument is the phase error
            const double re = ii[j] * c + qq[j] * s;
            const double im = qq[j] * c - ii[j] * s;
            const double err = std::atan2(im, re);
            integ_ += err;
            const double w = kp_ * err + ki_ * integ_;   // radians a sample: the locked loop's frequency is the input's
            phi_ = std::fmod(phi_ + w, 2 * pi);
            out[j] = (float)(w * fs_ / (2 * pi));
        }
    }

private:
    double fs_ = 1, kp_ = 0, ki_ = 0, phi_ = 0, integ_ = 0;
};

}  // namespace dect2
