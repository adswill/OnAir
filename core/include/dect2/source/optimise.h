// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// One-click Optimise: tries each candidate setting (gain steps, sample rates, bandwidths) for a few seconds, scores it by the measured decode quality, keeps
// the best and restores the start when nothing beats it. Pure search logic: the caller applies `current()` to the radio / engine and feeds measurements.
// Receive settings only; never touches transmit.
#pragma once
#include <string>
#include <vector>

namespace dect2 {

struct OptCandidate {
    enum Kind { Gain, Rate, Bandwidth } kind = Gain;
    double value = 0;       // dB, Hz, Hz
};

struct OptMeasure { double score = 0; bool overload = false; bool locked = false; };   // score: margin dB or decode rate; overload: the ADC clipped

class SignalOptimiser {
public:
    // candidates are tried in order; `startValues[kind]` is what to restore. A candidate must beat the best by `minGain` to win.
    void start(const std::vector<OptCandidate>& cands, double startGain, double startRate, double startBw, double minGain = 0.5);
    bool active() const { return active_; }
    bool cancel();                              // true if it was active; current() then gives the start settings
    // Feed the measurement of the candidate being tried. Returns true when the settings to apply changed (see current()).
    bool update(const OptMeasure& m);
    struct Settings { double gainDb, rateHz, bwHz; };
    Settings current() const { return cur_; }
    bool finished() const { return done_; }
    bool improved() const { return improved_; }
    // plain-words reason after finishing: what limits reception
    std::string verdict() const;
private:
    void apply(const OptCandidate& c);
    std::vector<OptCandidate> c_;
    Settings start_{0, 0, 0}, cur_{0, 0, 0}, best_{0, 0, 0};
    double bestScore_ = -1e9, startScore_ = -1e9, minGain_ = 0.5;
    size_t i_ = 0;
    bool active_ = false, done_ = false, improved_ = false, sawOverload_ = false, overloadedBest_ = false, anyLocked_ = false, gotStart_ = false;
};

}  // namespace dect2
