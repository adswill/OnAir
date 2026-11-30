// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// FLARM proximity alert, pure logic (no UI): is an aircraft inside a horizontal distance and an altitude band around the station, and
// has it just entered. Leaving takes 15 % more than the limits (hysteresis), so an aircraft at the edge does not alert again and again.
#pragma once
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace dect2 {

// where an aircraft is seen from the station
struct ZoneGeo {
    double distKm = 0;       // great-circle distance
    double bearingDeg = 0;   // initial bearing from the station, 0..360 clockwise from north
    double relAltM = 0;      // aircraft altitude minus the station altitude
};

// haversine distance (Earth radius 6371.0088 km), initial bearing and altitude difference
ZoneGeo zoneGeometry(double stLat, double stLon, double stAltM, double acLat, double acLon, double acAltM);

struct ZoneSpec {
    bool on = false;         // off by default
    double radiusKm = 5;     // horizontal distance limit
    double bandM = 300;      // altitude band limit, plus or minus metres
};

class ZoneWatch {
public:
    static constexpr double kExit = 1.15;   // an aircraft is treated as having left only beyond the limits times this

    // true once when the aircraft enters the zone; false while it stays in, and false on its way out
    bool update(uint32_t id, const ZoneSpec& z, const ZoneGeo& g);
    bool isInside(uint32_t id) const;
    // drop the aircraft that are no longer in the table, so a returning aircraft alerts again
    void keepOnly(const std::vector<uint32_t>& ids);
    void clear() { in_.clear(); }

    // inside the limits times factor (1 for entering, kExit for leaving)
    static bool inside(const ZoneSpec& z, const ZoneGeo& g, double factor);

private:
    std::unordered_map<uint32_t, bool> in_;
};

} // namespace dect2
