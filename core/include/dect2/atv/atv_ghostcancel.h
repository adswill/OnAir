// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Analogue TV ghost cancellation: an IIR echo canceller. The ghost is a late copy of the picture, x[n] = s[n] + g s[n-D] with D fractional, so the inverse is
// y[n] = x[n] - sum_i c_i y[n-L_i]: the taps sit on the lags around the rough delay and their weights start at the echo (linear interpolation of the fractional delay).
// The taps adapt by NLMS along the recursive gradient (dy/dc through the feedback loop) in train(), on the samples whose clean value is known (sync tip, back porch, burst); a NaN reference marks an unknown sample (picture),
// which the canceller runs through without adapting. The initial delay and gain come from atvFindGhost.
#pragma once
#include <array>
#include <cmath>
#include <cstddef>

namespace dect2 {

class AtvGhostCanceller {
public:
    static constexpr int kReach = 5;                     // taps at lags K-5 .. K+5, K = floor(delay): covers a rough delay of +-2 samples and the echo's sinc tails
    static constexpr int kTaps = 2 * kReach + 1;
    static constexpr int kRing = 1024;                   // past outputs kept (a power of two); delays up to kRing - kReach - 2 samples
    static constexpr double kMaxGain = 0.9;              // sum |c_i| stays below this, so the recursion stays stable
    static constexpr double kMu = 0.5;                   // NLMS step (stable for 0 < mu < 2)

    void reset() {
        y_.fill(0.f);
        for (auto& d : dp_) d.fill(0.f);
        c_.fill(0.0);
        n_ = 0;
        lag0_ = kReach + 1;
    }

    // delaySamples: the echo's delay in samples (may be fractional); gain: its amplitude relative to the picture (negative for an inverted ghost)
    void setInitial(double delaySamples, double gain) {
        reset();
        const double lo = kReach + 1.0, hi = kRing - kReach - 2.0;
        delaySamples = delaySamples < lo ? lo : delaySamples > hi ? hi : delaySamples;
        lag0_ = (int)std::floor(delaySamples);
        const double f = delaySamples - lag0_;
        const double g = gain < -kMaxGain ? -kMaxGain : gain > kMaxGain ? kMaxGain : gain;
        c_[kReach] = g * (1.0 - f);        // the echo at lag K, weight (1-f) ...
        c_[kReach + 1] = g * f;            // ... and at lag K+1, weight f
    }

    // one output sample with the taps as they are: no gradient work, so it costs the echo sum only
    float process(float x) { return step(x, false, 0.f); }

    // runs the canceller over n samples and adapts on the ones with a known clean value (clean[i] NaN = unknown); the gradient is only computed for those
    void train(const float* x, const float* clean, size_t n) {
        for (size_t i = 0; i < n; i++) step(x[i], true, clean[i]);
    }

private:
    int lagOf(int i) const { return lag0_ - kReach + i; }

    float step(float x, bool adapt, float ref) {
        std::array<float, kTaps> phi, dy;
        double echo = 0;
        for (int i = 0; i < kTaps; i++) {
            phi[(size_t)i] = y_[(n_ - (size_t)lagOf(i)) & (kRing - 1)];
            echo += c_[(size_t)i] * phi[(size_t)i];
        }
        const float y = x - (float)echo;
        const bool learn = adapt && !std::isnan(ref);
        // dy[n]/dc_i through the feedback loop: p_i[n] = -y[n-L_i] - sum_j c_j p_i[n-L_j]; only on the samples that adapt (else the history is zero)
        for (int i = 0; i < kTaps; i++) {
            if (!learn) { dy[(size_t)i] = 0.f; continue; }
            double p = -(double)phi[(size_t)i];
            for (int j = 0; j < kTaps; j++) p -= c_[(size_t)j] * dp_[(size_t)i][(n_ - (size_t)lagOf(j)) & (kRing - 1)];
            dy[(size_t)i] = (float)p;
        }
        if (learn) {
            const double err = (double)ref - y;
            double pw = 1e-3;
            for (int i = 0; i < kTaps; i++) pw += (double)dy[(size_t)i] * dy[(size_t)i];
            double sum = 0;
            for (int i = 0; i < kTaps; i++) {
                c_[(size_t)i] += kMu * err * dy[(size_t)i] / pw;
                sum += std::fabs(c_[(size_t)i]);
            }
            if (sum > kMaxGain)
                for (double& c : c_) c *= kMaxGain / sum;
        }
        for (int i = 0; i < kTaps; i++) dp_[(size_t)i][n_ & (kRing - 1)] = dy[(size_t)i];
        y_[n_ & (kRing - 1)] = y;
        n_++;
        return y;
    }

    std::array<float, kRing> y_{};
    std::array<std::array<float, kRing>, kTaps> dp_{};   // past dy/dc_i per tap, for the recursive gradient
    std::array<double, kTaps> c_{};
    size_t n_ = 0;
    int lag0_ = kReach + 1;
};

} // namespace dect2
