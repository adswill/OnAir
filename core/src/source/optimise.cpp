// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/source/optimise.h"

namespace dect2 {

void SignalOptimiser::start(const std::vector<OptCandidate>& cands, double g, double r, double b, double minGain) {
    c_ = cands; start_ = cur_ = best_ = {g, r, b}; minGain_ = minGain;
    bestScore_ = startScore_ = -1e9; i_ = 0; active_ = !c_.empty(); done_ = !active_; improved_ = false;
    sawOverload_ = overloadedBest_ = anyLocked_ = false; gotStart_ = false;
}
bool SignalOptimiser::cancel() {
    if (!active_) return false;
    active_ = false; done_ = true; cur_ = start_; return true;
}
void SignalOptimiser::apply(const OptCandidate& c) {
    if (c.kind == OptCandidate::Gain) cur_.gainDb = c.value;
    else if (c.kind == OptCandidate::Rate) cur_.rateHz = c.value;
    else cur_.bwHz = c.value;
}
bool SignalOptimiser::update(const OptMeasure& m) {
    if (!active_) return false;
    if (m.locked) anyLocked_ = true;
    if (m.overload) sawOverload_ = true;
    const double sc = m.overload ? m.score - 100 : m.score;   // an overloaded step never wins
    if (!gotStart_) {   // the first measurement is the starting settings
        gotStart_ = true; startScore_ = bestScore_ = sc; overloadedBest_ = m.overload; best_ = cur_;
    } else {
        if (sc > bestScore_ + minGain_) { bestScore_ = sc; best_ = cur_; overloadedBest_ = m.overload; }
        i_++;
    }
    if (i_ >= c_.size()) {   // all tried: settle on the best (the start when nothing beat it)
        active_ = false; done_ = true;
        improved_ = bestScore_ > startScore_ + minGain_ - 1e-9 && (best_.gainDb != start_.gainDb || best_.rateHz != start_.rateHz || best_.bwHz != start_.bwHz);
        cur_ = improved_ ? best_ : start_;
        return true;
    }
    cur_ = best_;                  // each candidate is tried against the best so far, one knob changed
    apply(c_[i_]);
    return true;
}
std::string SignalOptimiser::verdict() const {
    if (!done_) return "";
    if (!anyLocked_) return "Nothing decoded in any setting: the signal is too weak or not there: try a better antenna";
    if (sawOverload_ && improved_) return "The radio was overloaded: the best setting uses less gain";
    if (sawOverload_) return "The radio overloads at higher gain: keep the gain lower or add a filter";
    if (improved_) return "Found a better setting";
    return "Nothing helped: the signal is weak, a better antenna or a better position would help";
}

}  // namespace dect2
