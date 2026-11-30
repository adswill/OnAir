// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// PilotAware P3i proximity alert, pure logic (no UI): distance and bearing of an aircraft from the receiver, and whether it has just
// entered the distance and altitude band. Leaving takes 15 % more than the limits (hysteresis), so an aircraft at the edge alerts once.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace dect2 {
namespace p3iprox {

// where an aircraft is seen from the receiver
struct Geo {
    double distKm = 0;       // great-circle distance
    double bearingDeg = 0;   // initial bearing from the receiver, 0..360 clockwise from north
    double relAltM = 0;      // aircraft altitude minus the receiver altitude
};

// haversine distance (Earth radius 6371.0088 km), initial bearing and altitude difference
inline Geo geometry(double stLat, double stLon, double stAltM, double acLat, double acLon, double acAltM) {
    const double r = M_PI / 180.0;
    const double p1 = stLat * r, p2 = acLat * r, dp = p2 - p1, dl = (acLon - stLon) * r;
    const double h = std::sin(dp / 2) * std::sin(dp / 2) + std::cos(p1) * std::cos(p2) * std::sin(dl / 2) * std::sin(dl / 2);
    const double d = 2.0 * 6371.0088 * std::asin(std::min(1.0, std::sqrt(h)));
    const double y = std::sin(dl) * std::cos(p2);
    const double x = std::cos(p1) * std::sin(p2) - std::sin(p1) * std::cos(p2) * std::cos(dl);
    Geo g;
    g.distKm = d;
    g.bearingDeg = std::fmod(std::atan2(y, x) / r + 360.0, 360.0);
    g.relAltM = acAltM - stAltM;
    return g;
}

struct Spec {
    bool on = false;         // off by default
    double radiusKm = 2;     // horizontal distance limit
    double bandM = 300;      // altitude band limit, plus or minus metres
};

// inside the limits times factor (1 for entering, kExit for leaving)
inline bool inside(const Spec& s, const Geo& g, double factor) {
    return g.distKm <= s.radiusKm * factor && std::fabs(g.relAltM) <= s.bandM * factor;
}

class Watch {
public:
    static constexpr double kExit = 1.15;   // an aircraft is treated as having left only beyond the limits times this

    // true once when the aircraft enters the zone; false while it stays in, and false on its way out
    bool update(uint32_t id, const Spec& s, const Geo& g) {
        if (!s.on) return false;
        bool& in = in_[id];
        if (!in) {
            if (inside(s, g, 1.0)) { in = true; return true; }
            return false;
        }
        if (!inside(s, g, kExit)) in = false;
        return false;
    }
    bool isInside(uint32_t id) const {
        const auto it = in_.find(id);
        return it != in_.end() && it->second;
    }
    // drop the aircraft that are no longer in the table, so a returning aircraft alerts again
    void keepOnly(const std::vector<uint32_t>& ids) {
        const std::unordered_set<uint32_t> keep(ids.begin(), ids.end());
        for (auto it = in_.begin(); it != in_.end();) it = keep.count(it->first) ? std::next(it) : in_.erase(it);
    }
    void clear() { in_.clear(); }

private:
    std::unordered_map<uint32_t, bool> in_;
};

} // namespace p3iprox
} // namespace dect2
