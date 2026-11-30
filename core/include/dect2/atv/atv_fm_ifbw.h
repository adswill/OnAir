// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Analogue TV FM sound, weak signals: the sound IF bandwidth follows the measured FM deviation (atv_front.cpp, AtvSound, only while
// "Weak FM sound" is on). Carson's rule: the IF needs 2 x (peak deviation + audio band), here the audio band is 15 kHz. The peak is the
// largest instantaneous frequency over a half-second window; the target is clamped to 60..250 kHz.
// The width moves toward the target at most 8 % a second of its own value, so it never pumps, and a one-second burst of noise cannot move
// it by more than 8 %. Pure logic: no filter here, the caller designs the IF low-pass from width().
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>

namespace dect2 {

class AtvFmIfBw {
public:
    static constexpr double kMinHz = 60e3, kMaxHz = 250e3, kAudioHz = 15e3, kWinSec = 0.5, kSlewPerSec = 0.08, kStartHz = 100e3;

    // fs: the sample rate of the frequency input (the sound IF rate)
    void configure(double fs) {
        fs_ = fs;
        win_ = std::max<size_t>(1, (size_t)std::lround(fs * kWinSec));
        reset();
    }
    void reset() { width_ = kStartHz; target_ = kStartHz; peak_ = 0; n_ = 0; }
    // f: instantaneous frequency in Hz, n samples; the width is the IF bandwidth in Hz
    void update(const float* f, size_t n) {
        for (size_t j = 0; j < n; j++) {
            peak_ = std::max(peak_, (double)std::fabs(f[j]));
            if (++n_ >= win_) {
                target_ = std::clamp(2 * (peak_ + kAudioHz), kMinHz, kMaxHz);
                peak_ = 0; n_ = 0;
            }
            // slew: at most kSlewPerSec of the current width in one second
            const double step = kSlewPerSec * width_ / fs_;
            width_ += std::clamp(target_ - width_, -step, step);
        }
    }
    double widthHz() const { return width_; }

private:
    double fs_ = 250e3;
    size_t win_ = 125000;
    double width_ = kStartHz, target_ = kStartHz, peak_ = 0;
    size_t n_ = 0;
};

}  // namespace dect2
