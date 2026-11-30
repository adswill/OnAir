// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "radar/radar_timeline.h"
#include <algorithm>

namespace dect2::radar {

void RadarTimeline::hear(const std::string& key, const std::string& band, double t, PriClass pri) {
    auto it = std::find_if(emitters_.begin(), emitters_.end(), [&](const RadarEmitter& e) { return e.key == key; });
    if (it == emitters_.end()) {
        RadarEmitter e;
        e.key = key;
        e.band = band;
        e.firstHeard = t;
        e.lastHeard = t;
        e.pri = pri;
        e.hits = 1;
        emitters_.push_back(e);
        return;
    }
    it->firstHeard = std::min(it->firstHeard, t);
    it->lastHeard = std::max(it->lastHeard, t);
    if (pri != PriClass::Unknown) it->pri = pri;
    it->hits++;
}

const RadarEmitter* RadarTimeline::find(const std::string& key) const {
    auto it = std::find_if(emitters_.begin(), emitters_.end(), [&](const RadarEmitter& e) { return e.key == key; });
    return it == emitters_.end() ? nullptr : &*it;
}

} // namespace dect2::radar
