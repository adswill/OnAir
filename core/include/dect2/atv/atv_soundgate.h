// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Clean-up of the analogue TV FM sound, on the de-emphasised audio at the discriminator rate, before the 15 kHz low-pass (atv_front.cpp).
// Noise gate (off by default, setGateOn): the level of the audio (click-suppressed, 10 ms average) is compared with a noise floor that
// follows the quietest level seen: it falls to a pause with a time constant (50 ms, so a dip of the noise does not set it) and rises only
// slowly, and only while the level looks like noise (within 6 dB of the floor). The gate closes when the level is less than closeDb above
// the floor (after a short hang) and opens again above openDb, so hiss between words is muted while the speech level, well above the
// floor, keeps it open. A sustained speech level never drags the floor up, so the gate does not chop it; a noise rise of more than 6 dB
// leaves the gate open (fails open, no muting). The floor is seeded from the level during the first 50 ms, while the level settles.
// Click suppressor: a sample far above the running median of its 9-sample neighbourhood, with quiet neighbours, is replaced by the mean of
// its two neighbours. That needs look-ahead, so the output comes out kDelay samples late (zeros before the first input).
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace dect2 {

struct AtvSoundGateParams {
    double openDb = 9;                               // the gate opens when the level is this far above the noise floor, dB
    double closeDb = 5;                              // and closes below this (hysteresis between the two)
    double hangMs = 3;                               // the level must stay below closeDb this long before the gate closes
    double levelMs = 10;                             // averaging time of the level (a 1 ms average dips too deep for a floor)
    double floorFallMs = 50;                         // time constant of the noise floor falling to a quieter level
    double floorRiseMs = 1000;                       // time constant of the noise floor rising (only while the level looks like noise)
    double warmMs = 50;                              // the floor follows the level for this long at the start
    double attackMs = 1;                             // closing
    double releaseMs = 10;                           // opening
    double clickRatio = 4;                           // a click stands above ratio * running median ...
    double clickFloor = 0.25;                        // ... and above this (full scale = 1)
};

class AtvSoundGate {
public:
    static constexpr int kDelay = 4;                 // click suppressor look-ahead, samples
    using Params = AtvSoundGateParams;

    void configure(double fs, const Params& p = Params()) {
        fs_ = fs; p_ = p;
        levK_ = 1 - std::exp(-1 / (p.levelMs * 1e-3 * fs));
        riseK_ = 1 - std::exp(-1 / (p.floorRiseMs * 1e-3 * fs));
        fallK_ = 1 - std::exp(-1 / (p.floorFallMs * 1e-3 * fs));
        warmN_ = (int64_t)(p.warmMs * 1e-3 * fs);
        attK_ = std::exp(-1 / (p.attackMs * 1e-3 * fs));
        relK_ = std::exp(-1 / (p.releaseMs * 1e-3 * fs));
        hangN_ = (int64_t)(p.hangMs * 1e-3 * fs);
        reset();
    }

    void reset() {
        lev_ = 0; floor_ = 0; hold_ = 0;
        open_ = true; gain_ = 1;
        std::memset(ring_, 0, sizeof ring_);
        t_ = 0;
    }

    bool open() const { return open_; }
    // the noise gate: off = only the click suppressor runs and the gain stays at 1
    void setGateOn(bool on) { gateOn_ = on; if (!on) open_ = true; }
    bool gateOn() const { return gateOn_; }

    // in place: x holds n audio samples and is replaced by the output, which lags the input by kDelay samples
    void process(float* x, size_t n) {
        if (fs_ <= 0) return;
        for (size_t j = 0; j < n; j++) {
            // click suppressor: the window is the samples c-4 .. c+4, c being the newest input minus kDelay
            ring_[t_ & 15] = x[j];
            t_++;
            float w[9], a[9];
            for (int k = 0; k < 9; k++) { w[k] = ring_[(t_ - 9 + k) & 15]; a[k] = std::fabs(w[k]); }
            std::nth_element(a, a + 4, a + 9);
            const float lim = (float)p_.clickRatio * a[4];
            const float ca = std::fabs(w[4]);
            float y = w[4];
            if (ca > (float)p_.clickFloor && ca > lim && std::fabs(w[3]) <= lim && std::fabs(w[5]) <= lim) y = 0.5f * (w[3] + w[5]);
            if (gateOn_) updateGate(y);
            // gate gain, one pole per direction
            const double target = open_ ? 1.0 : 0.0;
            gain_ = target + (gain_ - target) * (target < gain_ ? attK_ : relK_);
            x[j] = (float)(y * gain_);
        }
    }

private:
    // the level against the noise floor, with hysteresis and a short hang
    void updateGate(double y) {
        lev_ += levK_ * (y * y - lev_);
        if (t_ < warmN_ || floor_ <= 0) floor_ = lev_;                             // seeded while the level settles
        else if (lev_ < floor_) floor_ += fallK_ * (lev_ - floor_);                // falls to a quieter level with a time constant
        else if (lev_ < 4.0 * floor_) floor_ += riseK_ * (lev_ - floor_);          // rises slowly, only while it looks like noise
        const double snr = 10 * std::log10((lev_ + 1e-10) / (floor_ + 1e-10));
        if (open_) {
            if (snr < p_.closeDb) { if (++hold_ >= hangN_) { open_ = false; hold_ = 0; } }
            else hold_ = 0;
        } else {
            hold_ = 0;
            if (snr > p_.openDb) open_ = true;
        }
    }

    double fs_ = 0, levK_ = 1, riseK_ = 0, fallK_ = 0, attK_ = 0, relK_ = 0;
    int64_t hangN_ = 0, warmN_ = 0;
    Params p_;
    double lev_ = 0, floor_ = 0, gain_ = 1;
    int64_t hold_ = 0;
    bool open_ = true, gateOn_ = false;
    float ring_[16] = {};
    int64_t t_ = 0;
};

} // namespace dect2
