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

// Drives SignalOptimiser against a live radio over time: sets one gain, waits `settleSec` for it to reach the samples, averages the margin over
// `measureSec`, then moves on. The caller applies gainDb() whenever tick() returns true and feeds the mode's margin every frame. Receive only.
struct OptSample { bool locked = false; double marginDb = 0; bool overload = false; };
struct OptTiming { double settleSec = 1.5, measureSec = 3.0; };
class OptimiseRun {
public:
    using Timing = OptTiming;
    // gains lo..hi in `step` dB are tried (the start gain is measured first)
    void start(double now, double startGain, double lo, double hi, double step, Timing t = {});
    bool tick(double now, const OptSample& s);   // true when gainDb() changed
    bool cancel();                               // true if it was running; gainDb() is then the start
    bool active() const { return opt_.active(); }
    bool finished() const { return opt_.finished(); }
    bool improved() const { return opt_.improved(); }
    double gainDb() const { return opt_.current().gainDb; }
    double startGainDb() const { return start_; }
    double progress() const { return total_ ? double(opt_.active() ? done_ : total_) / total_ : 0; }
    std::string verdict() const { return opt_.verdict(); }
private:
    SignalOptimiser opt_;
    Timing t_;
    double start_ = 0, tStep_ = 0, sum_ = 0;
    int n_ = 0, nLocked_ = 0, done_ = 0, total_ = 0;
    bool over_ = false;
};

}  // namespace dect2
