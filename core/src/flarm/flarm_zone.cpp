// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/flarm/flarm_zone.h"
#include <algorithm>
#include <cmath>
#include <iterator>
#include <unordered_set>

namespace dect2 {

ZoneGeo zoneGeometry(double stLat, double stLon, double stAltM, double acLat, double acLon, double acAltM) {
    const double r = M_PI / 180.0;
    const double p1 = stLat * r, p2 = acLat * r, dp = p2 - p1, dl = (acLon - stLon) * r;
    const double h = std::sin(dp / 2) * std::sin(dp / 2) + std::cos(p1) * std::cos(p2) * std::sin(dl / 2) * std::sin(dl / 2);
    const double d = 2.0 * 6371.0088 * std::asin(std::min(1.0, std::sqrt(h)));
    const double y = std::sin(dl) * std::cos(p2);
    const double x = std::cos(p1) * std::sin(p2) - std::sin(p1) * std::cos(p2) * std::cos(dl);
    double brg = std::fmod(std::atan2(y, x) / r + 360.0, 360.0);
    ZoneGeo g;
    g.distKm = d;
    g.bearingDeg = brg;
    g.relAltM = acAltM - stAltM;
    return g;
}

bool ZoneWatch::inside(const ZoneSpec& z, const ZoneGeo& g, double factor) {
    return g.distKm <= z.radiusKm * factor && std::fabs(g.relAltM) <= z.bandM * factor;
}

bool ZoneWatch::update(uint32_t id, const ZoneSpec& z, const ZoneGeo& g) {
    if (!z.on) return false;
    bool& in = in_[id];
    if (!in) {
        if (inside(z, g, 1.0)) { in = true; return true; }
        return false;
    }
    if (!inside(z, g, kExit)) in = false;
    return false;
}

bool ZoneWatch::isInside(uint32_t id) const {
    const auto it = in_.find(id);
    return it != in_.end() && it->second;
}

void ZoneWatch::keepOnly(const std::vector<uint32_t>& ids) {
    const std::unordered_set<uint32_t> keep(ids.begin(), ids.end());
    for (auto it = in_.begin(); it != in_.end();) it = keep.count(it->first) ? std::next(it) : in_.erase(it);
}

} // namespace dect2
