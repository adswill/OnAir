// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Clean-up of the analogue TV FM sound, on the de-emphasised audio at the discriminator rate, before the 15 kHz low-pass (atv_front.cpp).
// Noise gate (off by default, setGateOn): the out-of-band noise of the raw discriminator (above the audio band, before de-emphasis) is averaged.
// The gate closes (attack) above threshold + hysteresis and opens again (release) below the threshold, so hiss between words and near the FM
// threshold is muted. The threshold is not calibrated, so at low CNR it also mutes speech: it stays off unless the user asks for it.
// Click suppressor: a sample far above the running median of its 9-sample neighbourhood, with quiet neighbours, is replaced by the mean of
// its two neighbours. That needs look-ahead, so the output comes out kDelay samples late (zeros before the first input).
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <cstdio>  // PROBE

namespace dect2 {

struct AtvSoundGateParams {
    double thresholdDb = -26;                        // out-of-band noise, dB (mean square) re full deviation
    double hysteresisDb = 3;                         // the gate closes above threshold + hysteresis
    double attackMs = 5;                             // closing
    double releaseMs = 50;                           // opening
    double noiseMs = 10;                             // averaging time of the noise estimate
    double bandHz = 15e3;                            // audio band edge: the noise is what lies above it
    double clickRatio = 4;                           // a click stands above ratio * running median ...
    double clickFloor = 0.25;                        // ... and above this (full scale = 1)
};

class AtvSoundGate {
public:
    static constexpr int kDelay = 4;                 // click suppressor look-ahead, samples
    using Params = AtvSoundGateParams;

    void configure(double fs, const Params& p = Params()) {
        fs_ = fs; p_ = p;
        const double pi = 3.14159265358979323846;
        hpA_ = 1.0 / (1.0 + 2 * pi * p.bandHz / fs);         // one-pole high-pass: alpha = 1 / (1 + 2 pi fc / fs)
        noiseK_ = 1 - std::exp(-1 / (p.noiseMs * 1e-3 * fs));
        attK_ = std::exp(-1 / (p.attackMs * 1e-3 * fs));
        relK_ = std::exp(-1 / (p.releaseMs * 1e-3 * fs));
        reset();
    }

    void reset() {
        x1_ = y1_ = x2_ = y2_ = 0;
        ema_ = 0; open_ = true; gain_ = 1;
        std::memset(ring_, 0, sizeof ring_);
        t_ = 0;
    }

    bool open() const { return open_; }
    // the noise gate: off = only the click suppressor runs and the gain stays at 1
    void setGateOn(bool on) { gateOn_ = on; if (!on) open_ = true; }
    bool gateOn() const { return gateOn_; }

    // in place: x holds n audio samples and is replaced by the output, which lags the input by kDelay samples;
    // disc holds the raw discriminator (same length), discScale maps it to full deviation = 1 (1 / deviation in Hz)
    void process(float* x, const float* disc, size_t n, double discScale = 1.0) {
        if (fs_ <= 0) return;
        const double thr = p_.thresholdDb, close = thr + p_.hysteresisDb;
        double dbMin = 1e9, dbMax = -1e9; size_t nClosed = 0;  // PROBE
        for (size_t j = 0; j < n; j++) {
            const float v = x[j];
            if (gateOn_) {
                // noise estimate: two cascaded one-pole high-passes, mean square
                const double d = disc[j] * discScale;
                const double s1 = hpA_ * (y1_ + d - x1_);  x1_ = d;  y1_ = s1;
                const double s2 = hpA_ * (y2_ + s1 - x2_); x2_ = s1; y2_ = s2;
                ema_ += noiseK_ * (s2 * s2 - ema_);
                const double db = 10 * std::log10(std::max(ema_, 1e-12));
                dbMin = std::min(dbMin, db); dbMax = std::max(dbMax, db); if (!open_) nClosed++;  // PROBE
                if (open_) { if (db > close) open_ = false; }
                else if (db < thr) open_ = true;
            }
            // click suppressor: the window is the samples c-4 .. c+4, c being the newest input minus kDelay
            ring_[t_ & 15] = v;
            t_++;
            float w[9], a[9];
            for (int k = 0; k < 9; k++) { w[k] = ring_[(t_ - 9 + k) & 15]; a[k] = std::fabs(w[k]); }
            std::nth_element(a, a + 4, a + 9);
            const float lim = (float)p_.clickRatio * a[4];
            const float ca = std::fabs(w[4]);
            float y = w[4];
            if (ca > (float)p_.clickFloor && ca > lim && std::fabs(w[3]) <= lim && std::fabs(w[5]) <= lim) y = 0.5f * (w[3] + w[5]);
            // gate gain, one pole per direction
            const double target = open_ ? 1.0 : 0.0;
            gain_ = target + (gain_ - target) * (target < gain_ ? attK_ : relK_);
            x[j] = (float)(y * gain_);
        }
        if (gateOn_) printf("GATEDBG thr=%g close=%g noise_db min=%.1f max=%.1f closed_frac=%.3f\n", thr, close, dbMin, dbMax, (double)nClosed / (double)n);  // PROBE
    }

private:
    double fs_ = 0, hpA_ = 1, noiseK_ = 1, attK_ = 0, relK_ = 0;
    Params p_;
    double x1_ = 0, y1_ = 0, x2_ = 0, y2_ = 0, ema_ = 0, gain_ = 1;
    bool open_ = true, gateOn_ = false;
    float ring_[16] = {};
    int64_t t_ = 0;
};

} // namespace dect2
