// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Reading trend of one wireless M-Bus meter (pure logic, no ImGui; tests/wmbus/test_wmbus_trend.cpp covers it).
// A fixed-size ring keeps the last readings (time, value, unit). The change and the rate are taken over the readings since the
// register last stepped back (a replaced or reset meter starts again), so a reset never shows as a negative use.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace dect2 {

constexpr size_t kWmbusTrendMax = 60;   // readings kept per meter

class WmbusTrend {
public:
    struct Sample {
        int64_t t = 0;              // Unix seconds (UTC)
        double value = 0;
        std::string unit;           // "m3", "kWh", ...
    };

    explicit WmbusTrend(size_t cap = kWmbusTrendMax) : cap_(cap ? cap : 1) {}

    // Adds a reading. A reading not newer than the last one (a repeated frame) is ignored: returns false.
    bool push(int64_t t, double value, const std::string& unit);

    size_t size() const { return buf_.size(); }
    size_t capacity() const { return cap_; }
    // i = 0 is the oldest kept reading, size() - 1 the newest. Requires i < size().
    const Sample& at(size_t i) const { return buf_[(head_ + i) % buf_.size()]; }
    // The values, oldest first, for a plot.
    std::vector<float> values() const;

    // Change since the register last stepped back: newest value minus the first reading of that run. False with fewer than
    // two readings in the run.
    bool delta(double& out) const;
    // The same change per hour over the time it took. False when delta() is false or the run spans no time.
    bool ratePerHour(double& out) const;

    void clear() { buf_.clear(); head_ = 0; }

private:
    // index (into at()) of the first reading of the current run: after the last step back, or 0
    size_t runStart() const;
    size_t cap_;
    std::vector<Sample> buf_;   // grows to cap_, then overwritten at head_ (the oldest)
    size_t head_ = 0;
};

inline bool WmbusTrend::push(int64_t t, double value, const std::string& unit) {
    if (!buf_.empty() && t <= at(size() - 1).t) return false;
    Sample s{t, value, unit};
    if (buf_.size() < cap_) buf_.push_back(s);
    else { buf_[head_] = s; head_ = (head_ + 1) % cap_; }
    return true;
}

inline std::vector<float> WmbusTrend::values() const {
    std::vector<float> v;
    v.reserve(buf_.size());
    for (size_t i = 0; i < buf_.size(); i++) v.push_back((float)at(i).value);
    return v;
}

inline size_t WmbusTrend::runStart() const {
    size_t start = 0;
    for (size_t i = 1; i < buf_.size(); i++)
        if (at(i).value < at(i - 1).value) start = i;
    return start;
}

inline bool WmbusTrend::delta(double& out) const {
    if (buf_.size() < 2) return false;
    const size_t s = runStart();
    if (buf_.size() - s < 2) return false;
    out = at(buf_.size() - 1).value - at(s).value;
    return true;
}

inline bool WmbusTrend::ratePerHour(double& out) const {
    double d = 0;
    if (!delta(d)) return false;
    const size_t s = runStart();
    const int64_t span = at(buf_.size() - 1).t - at(s).t;
    if (span <= 0) return false;
    out = d * 3600.0 / (double)span;
    return true;
}

} // namespace dect2
