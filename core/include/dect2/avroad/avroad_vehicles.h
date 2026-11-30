// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The vehicle table behind the 802.11p map of the avroad family: the newest BSM or CAM position of each station, faded out after it stops
// being heard. Pure logic (no screen, no decoder); the map screen feeds it and draws what visible() returns.
#pragma once
#include <map>
#include <string>
#include <vector>

namespace dect2::avroad {

constexpr double kVehicleFadeStartSec = 30.0;   // a vehicle not heard for this long starts to fade
constexpr double kVehicleFadeSpanSec = 10.0;    // and is gone this much later

struct VehicleObs {
    std::string id;                 // station ID as decoded
    std::string kind;               // "BSM" or "CAM"
    double lat = 0, lon = 0;        // degrees
    double timeSec = 0;             // when it was heard, on the telemetry clock
    float speedMs = -1, headingDeg = -1;   // BSM speed and heading, -1 when not sent
    int stationType = -1;                  // CAM station type, -1 when not sent
};

class VehicleTable {
public:
    // Keeps the newest observation per station. An older one never replaces a newer one.
    void update(const VehicleObs& o) {
        auto it = v_.find(o.id);
        if (it == v_.end()) { v_.emplace(o.id, o); return; }
        if (o.timeSec >= it->second.timeSec) it->second = o;
    }

    // 1 up to kVehicleFadeStartSec after the last sighting, a linear fade over the next kVehicleFadeSpanSec, then 0.
    static double fadeAlpha(double ageSec) {
        if (ageSec <= kVehicleFadeStartSec) return 1.0;
        if (ageSec >= kVehicleFadeStartSec + kVehicleFadeSpanSec) return 0.0;
        return 1.0 - (ageSec - kVehicleFadeStartSec) / kVehicleFadeSpanSec;
    }

    // Removes the vehicles that have faded out by nowSec.
    void prune(double nowSec) {
        for (auto it = v_.begin(); it != v_.end();) {
            if (fadeAlpha(nowSec - it->second.timeSec) <= 0.0) it = v_.erase(it);
            else ++it;
        }
    }

    struct Shown { const VehicleObs* obs; double alpha; };
    // The vehicles still visible at nowSec (alpha above 0), in station ID order.
    std::vector<Shown> visible(double nowSec) const {
        std::vector<Shown> out;
        for (const auto& kv : v_) {
            const double a = fadeAlpha(nowSec - kv.second.timeSec);
            if (a > 0.0) out.push_back({&kv.second, a});
        }
        return out;
    }

    size_t size() const { return v_.size(); }
    void clear() { v_.clear(); }

private:
    std::map<std::string, VehicleObs> v_;
};

} // namespace dect2::avroad
