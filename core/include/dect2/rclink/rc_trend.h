// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Trend helpers of the RC link monitor, no radio: a series of (time, value) points over the last minutes, and a count of events per whole second.
// Times are the capture's own clock in seconds, so the counts do not depend on how fast the app runs.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace dect2 {

constexpr double kRcTrendSec = 180;   // the window the link screens plot

// Points of one series over the last `windowSec`, oldest first. A point closer than `minGapSec` to the last one replaces its value. Time going
// back by more than a second (a new capture) starts the series again.
class TrendSeries {
public:
    explicit TrendSeries(double windowSec = kRcTrendSec, double minGapSec = 0.5) : window_(windowSec), gap_(minGapSec) {}
    void add(double t, float v) {
        if (!pts_.empty()) {
            const double dt = t - pts_.back().t;
            if (dt < -1.0) pts_.clear();
            else if (dt < gap_) { pts_.back().v = v; return; }
        }
        pts_.push_back({t, v});
        while (!pts_.empty() && t - pts_.front().t > window_) pts_.erase(pts_.begin());
    }
    void clear() { pts_.clear(); }
    size_t size() const { return pts_.size(); }
    std::vector<float> values() const {
        std::vector<float> o;
        o.reserve(pts_.size());
        for (const auto& p : pts_) o.push_back(p.v);
        return o;
    }
private:
    struct Pt { double t; float v; };
    double window_, gap_;
    std::vector<Pt> pts_;
};

// Events per whole second over the last `seconds` seconds (a ring of one bin per second).
class RateRing {
public:
    explicit RateRing(size_t seconds = (size_t)kRcTrendSec) : bins_(seconds ? seconds : 1, 0) {}
    void count(double t, uint32_t n = 1) {
        const int64_t s = (int64_t)std::floor(t);
        if (!started_ || s < base_) { clear(); started_ = true; base_ = s; }
        else if (s > base_) {
            const int64_t span = std::min<int64_t>(s - base_, (int64_t)bins_.size());
            for (int64_t k = s - span + 1; k <= s; k++) bins_[idx(k)] = 0;
            base_ = s;
        }
        bins_[idx(s)] += n;
    }
    // the bins of the last complete second before `now`, oldest first
    std::vector<float> series(double now) const {
        std::vector<float> o(bins_.size(), 0.f);
        if (!started_) return o;
        const int64_t last = (int64_t)std::floor(now) - 1, n = (int64_t)bins_.size();
        for (size_t i = 0; i < bins_.size(); i++) {
            const int64_t k = last - (n - 1 - (int64_t)i);
            if (k > base_ || k <= base_ - n) continue;
            o[i] = (float)bins_[idx(k)];
        }
        return o;
    }
    void clear() { std::fill(bins_.begin(), bins_.end(), 0u); started_ = false; }
private:
    size_t idx(int64_t s) const { const int64_t n = (int64_t)bins_.size(); return (size_t)(((s % n) + n) % n); }
    std::vector<uint32_t> bins_;
    bool started_ = false;
    int64_t base_ = 0;
};

// The level of a link's newest report over time (a report is a Crossfire identification, a few per second at most). The UI offers the newest report
// on every pass, so a report is added once: its own time is the key, and a key already seen (the list stands still) adds nothing.
class ReportTrend {
public:
    explicit ReportTrend(double windowSec = kRcTrendSec) : series_(windowSec) {}
    void add(double reportSec, float level) {
        if (seen_ && reportSec == last_) return;
        seen_ = true;
        last_ = reportSec;
        series_.add(reportSec, level);
    }
    void clear() { series_.clear(); seen_ = false; }
    size_t size() const { return series_.size(); }
    std::vector<float> values() const { return series_.values(); }
private:
    TrendSeries series_;
    double last_ = 0;
    bool seen_ = false;
};

} // namespace dect2
