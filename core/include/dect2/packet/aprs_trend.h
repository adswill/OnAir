// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// APRS trend series: a time series per station and per value (weather, telemetry channels), for the small trend plots in a station's detail.
// Pure logic, header only: no receiver, no UI. A point is a value heard at a signal time; the store keeps the last 24 h, at most
// kTrendMaxPoints points per series, oldest first. NaN values are not stored. Telemetry bodies ("T#" frames, APRS101 chapter 13) are parsed here.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdlib>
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
    bool empty() const { return m_.empty(); }

private:
    std::map<std::string, std::map<std::string, std::vector<AprsTrendPoint>>> m_;
};

// An APRS telemetry body, the text after "T#": "sss,a1,a2,a3,a4,a5,bbbbbbbb". seq -1 when it is not a number (the "MIC" metadata sequence);
// an analog channel is NaN when the field is empty or not a number; bits -1 when absent, else the 8 digits as a number (bit 1 is the last digit).
struct AprsTelemetryBody {
    int seq = -1;
    double analog[5] = {NAN, NAN, NAN, NAN, NAN};
    int bits = -1;
};

inline bool aprsParseTelemetry(const std::string& body, AprsTelemetryBody& out) {
    out = AprsTelemetryBody();
    std::vector<std::string> f;
    size_t a = 0;
    for (;;) {
        const size_t c = body.find(',', a);
        f.push_back(body.substr(a, c == std::string::npos ? std::string::npos : c - a));
        if (c == std::string::npos) break;
        a = c + 1;
    }
    if (f.empty() || f.size() > 7) return false;
    auto number = [](const std::string& s, double& v) {
        if (s.empty()) return false;
        char* end = nullptr;
        v = std::strtod(s.c_str(), &end);
        return end == s.c_str() + s.size() && std::isfinite(v);
    };
    const std::string& q = f[0];
    if (!q.empty() && q.size() <= 4 && std::all_of(q.begin(), q.end(), [](char c) { return c >= '0' && c <= '9'; })) out.seq = std::atoi(q.c_str());
    for (size_t i = 1; i < f.size() && i <= 5; i++) { double v; if (number(f[i], v)) out.analog[i - 1] = v; }
    if (f.size() == 7 && f[6].size() == 8) {
        int b = 0;
        bool ok = true;
        for (char c : f[6]) { if (c != '0' && c != '1') { ok = false; break; } b = b * 2 + (c - '0'); }
        if (ok) out.bits = b;
    }
    return true;
}

} // namespace dect2
