// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// CW keying quality trend: a session series of speed (WPM), dit:dah ratio and character spacing for the focused signal, one point a
// second. The ideal keying is dashes of 3 dots and gaps between characters of 3 dots; the trend shows how a sender's keying drifts.
// Pure: no ImGui and no decoder state (the UI feeds it the telemetry).
#pragma once
#include <cmath>
#include <cstddef>
#include <vector>

namespace dect2::cw {

enum class KeyMetric { Wpm, DashRatio, GapDots };

struct KeyPoint {
    double sec = 0;         // signal seconds
    double wpm = 0;
    double dashRatio = 0;   // dash length in dots (ideal 3: a dit:dah ratio of 1:3)
    double gapDots = 0;     // gap between characters, in dots (ideal 3)
};

struct KeyMeans {
    double wpm = 0, dashRatio = 0, gapDots = 0;
};

class KeyTrend {
public:
    static constexpr double kIdealDashRatio = 3.0;
    static constexpr double kIdealGapDots = 3.0;
    static constexpr double kMinStepSec = 1.0;   // at most one point a second
    static constexpr size_t kMax = 900;          // the newest 15 minutes

    // Adds a point when the speed is known and the values are finite and positive. Returns false when no point was added. A time
    // that goes back (a new session, or a retune that restarted the clock) starts the series again.
    bool add(double sec, double wpm, double dashRatio, double gapDots) {
        if (!std::isfinite(sec) || sec < 0 || !finitePos(wpm) || !finitePos(dashRatio) || !finitePos(gapDots)) return false;
        if (!pts_.empty()) {
            const double last = pts_.back().sec;
            if (sec < last) pts_.clear();
            else if (sec - last < kMinStepSec) return false;
        }
        pts_.push_back(KeyPoint{sec, wpm, dashRatio, gapDots});
        if (pts_.size() > kMax) pts_.erase(pts_.begin());
        return true;
    }
    void clear() { pts_.clear(); }
    size_t size() const { return pts_.size(); }
    const KeyPoint& at(size_t i) const { return pts_[i]; }

    // one metric as x (seconds) and y, ready for a plot
    void series(KeyMetric m, std::vector<double>& xs, std::vector<double>& ys) const {
        xs.clear(); ys.clear();
        for (const KeyPoint& p : pts_) {
            xs.push_back(p.sec);
            ys.push_back(m == KeyMetric::Wpm ? p.wpm : m == KeyMetric::DashRatio ? p.dashRatio : p.gapDots);
        }
    }

    // the mean of every metric over the series (all zero when empty)
    KeyMeans means() const {
        KeyMeans out;
        if (pts_.empty()) return out;
        for (const KeyPoint& p : pts_) { out.wpm += p.wpm; out.dashRatio += p.dashRatio; out.gapDots += p.gapDots; }
        const double n = (double)pts_.size();
        out.wpm /= n; out.dashRatio /= n; out.gapDots /= n;
        return out;
    }

private:
    static bool finitePos(double v) { return std::isfinite(v) && v > 0; }
    std::vector<KeyPoint> pts_;
};

}   // namespace dect2::cw
