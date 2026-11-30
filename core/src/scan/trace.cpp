// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/scan/trace.h"
#include <algorithm>
#include <vector>
#include <cmath>
#include <limits>

namespace dect2 {
namespace scan {

namespace {
constexpr double kFloorRiseDb = 0.05;   // how far a point's floor may climb per hop
}

SpectrumTrace::SpectrumTrace(double loHz, double hiHz, size_t points, double windowSec)
    : lo_(loHz), hi_(hiHz), window_(windowSec > 0 ? windowSec : 5),
      db_(points ? points : 1, std::numeric_limits<double>::quiet_NaN()),
      floor_(db_.size(), std::numeric_limits<double>::quiet_NaN()) {}

void SpectrumTrace::addHop(double centreHz, double rateHz, double usableHz, const double* power, size_t n, double tSec) {
    if (!power || n < 2 || !(rateHz > 0) || !(usableHz > 0) || !(hi_ > lo_)) return;
    std::lock_guard<std::mutex> g(mu_);
    head_ = centreHz;
    if (!times_.empty() && tSec < times_.back()) times_.clear();   // a new pass: the clock starts again
    times_.push_back(tSec);
    while (!times_.empty() && times_.front() < tSec - window_) times_.pop_front();
    const double binHz = rateHz / (double)n;
    const size_t P = db_.size();
    const double step = (hi_ - lo_) / (double)P;
    // a point seen for the first time starts at this hop's noise level, not at its own level (a station already on the air would
    // otherwise read 0 dB until its floor crept up): the noise mean from the 20th percentile (exponential: 0.223 of the mean)
    double hopFloorDb = std::numeric_limits<double>::quiet_NaN();
    {
        std::vector<double> v(power + n / 8, power + n - n / 8);
        if (!v.empty()) {
            std::nth_element(v.begin(), v.begin() + (long)(v.size() / 5), v.end());
            hopFloorDb = 10.0 * std::log10(std::max(v[v.size() / 5] / 0.223, 1e-30));
        }
    }
    for (size_t j = 0; j < P; j++) {
        const double off = lo_ + ((double)j + 0.5) * step - centreHz;
        if (std::fabs(off) > usableHz / 2) continue;
        long bin = std::lround(off / binHz) + (long)(n / 2);
        bin = std::clamp(bin, 0L, (long)n - 1);
        const double level = 10.0 * std::log10(std::max(power[bin], 1e-30));
        db_[j] = level;
        // the local floor: a deep notch pulls it down at once, a signal only lifts it by kFloorRiseDb per hop
        double& f = floor_[j];
        f = std::isnan(f) ? (std::isnan(hopFloorDb) ? level : std::min(level, hopFloorDb)) : std::min(f + kFloorRiseDb, level);
    }
}

double SpectrumTrace::rateOf(const std::deque<double>& t) {
    if (t.size() < 2) return 0;
    const double span = t.back() - t.front();
    return span > 0 ? (double)(t.size() - 1) / span : 0;
}

double SpectrumTrace::hopsPerSec() const {
    std::lock_guard<std::mutex> g(mu_);
    return rateOf(times_);
}

TraceSnapshot SpectrumTrace::snapshot() const {
    std::lock_guard<std::mutex> g(mu_);
    TraceSnapshot s;
    s.loHz = lo_; s.hiHz = hi_; s.headHz = head_;
    s.hopsPerSec = rateOf(times_);
    s.db = db_;
    s.aboveDb.assign(db_.size(), std::numeric_limits<double>::quiet_NaN());
    bool any = false;
    for (size_t j = 0; j < db_.size(); j++) {
        const double v = db_[j];
        if (std::isnan(v)) continue;
        if (!any) { s.floorDb = s.topDb = v; any = true; }
        else { s.floorDb = std::min(s.floorDb, v); s.topDb = std::max(s.topDb, v); }
        s.aboveDb[j] = v - floor_[j];
        s.topAboveDb = std::max(s.topAboveDb, s.aboveDb[j]);
    }
    return s;
}

}  // namespace scan
}  // namespace dect2
