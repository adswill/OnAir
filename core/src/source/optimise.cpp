// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/source/optimise.h"
#include <cmath>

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

void OptimiseRun::start(double now, double g, double lo, double hi, double step, Timing t) {
    std::vector<OptCandidate> c;
    for (double v = lo; v <= hi + 1e-9; v += step) if (std::fabs(v - g) > 1e-9) c.push_back({OptCandidate::Gain, v});
    t_ = t; start_ = g; tStep_ = now; sum_ = 0; n_ = nLocked_ = done_ = 0; over_ = false;
    total_ = (int)c.size() + 1;
    opt_.start(c, g, 0, 0, 0.5);
}
bool OptimiseRun::cancel() { return opt_.cancel(); }
bool OptimiseRun::tick(double now, const OptSample& s) {
    if (!opt_.active()) return false;
    if (now - tStep_ < t_.settleSec) return false;   // the new gain is still reaching the samples
    n_++;
    if (s.locked) { nLocked_++; sum_ += s.marginDb; }
    if (s.overload) over_ = true;
    if (now - tStep_ < t_.settleSec + t_.measureSec) return false;
    const bool locked = nLocked_ * 2 > n_;   // the mode held the lock for most of the window
    OptMeasure m;
    m.locked = locked; m.overload = over_;
    m.score = locked ? sum_ / nLocked_ : -50;   // no lock reads far below any real margin
    const double before = opt_.current().gainDb;
    opt_.update(m);
    done_++;
    tStep_ = now; sum_ = 0; n_ = nLocked_ = 0; over_ = false;
    return opt_.current().gainDb != before || !opt_.active();
}

}  // namespace dect2
