// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// APRS trend series: a time series per station and per value (weather, telemetry channels), for the small trend plots in a station's detail.
// Pure logic, header only: no receiver, no UI. A point is a value heard at a signal time; the store keeps the last 24 h, at most
// kTrendMaxPoints points per series, oldest first. NaN values are not stored. The telemetry series come from the T# frames of aprs_telemetry.h.
#pragma once
#include <algorithm>
#include <cmath>
#include "aprs_telemetry.h"
#include <map>
#include <string>
#include <vector>

namespace dect2 {

struct AprsTrendPoint {
    double timeSec = 0;   // signal seconds, as PacketStation::lastHeardSec
    double value = 0;
};

constexpr double kTrendWindowSec = 24 * 3600.0;
constexpr size_t kTrendMaxPoints = 300;

class AprsTrendStore {
public:
    // One value of a station's series. Out of order points go to their place in time.
    void add(const std::string& call, const std::string& series, double timeSec, double value) {
        if (std::isnan(value) || std::isnan(timeSec)) return;
        std::vector<AprsTrendPoint>& v = m_[call][series];
        const AprsTrendPoint p{timeSec, value};
        if (v.empty() || timeSec >= v.back().timeSec) v.push_back(p);
        else v.insert(std::upper_bound(v.begin(), v.end(), p, [](const AprsTrendPoint& a, const AprsTrendPoint& b) { return a.timeSec < b.timeSec; }), p);
        // keep the window and the cap, measured from the newest point
        const double newest = v.back().timeSec;
        size_t drop = 0;
        while (drop < v.size() && newest - v[drop].timeSec > kTrendWindowSec) drop++;
        if (v.size() - drop > kTrendMaxPoints) drop = v.size() - kTrendMaxPoints;
        if (drop) v.erase(v.begin(), v.begin() + (long)drop);
    }
    // The series of one station; empty when it has none
    const std::vector<AprsTrendPoint>& get(const std::string& call, const std::string& series) const {
        static const std::vector<AprsTrendPoint> none;
        const auto c = m_.find(call);
        if (c == m_.end()) return none;
        const auto s = c->second.find(series);
        return s == c->second.end() ? none : s->second;
    }
    // The names of a station's series, sorted
    std::vector<std::string> seriesOf(const std::string& call) const {
        std::vector<std::string> out;
        const auto c = m_.find(call);
        if (c != m_.end()) for (const auto& s : c->second) out.push_back(s.first);
        return out;
    }
    void shiftTimes(double dt) { for (auto& c : m_) for (auto& s : c.second) for (auto& p : s.second) p.timeSec += dt; }
    void clear() { m_.clear(); }
    void forget(const std::string& call) { m_.erase(call); }
    bool empty() const { return m_.empty(); }

private:
    std::map<std::string, std::map<std::string, std::vector<AprsTrendPoint>>> m_;
};

// The scaled analog values of a T# frame into the station's series, named by its PARM. names (CH1 to CH5 when unnamed)
inline void aprsTrendAddTelemetry(AprsTrendStore& st, const std::string& call, double timeSec, const TelemetryDefs& defs, const int (&raw)[5]) {
    const auto v = aprsTelemetryApply(defs, raw);
    for (size_t i = 0; i < 5; i++) st.add(call, defs.names[i].empty() ? "CH" + std::to_string(i + 1) : defs.names[i], timeSec, v[i]);
}

} // namespace dect2
