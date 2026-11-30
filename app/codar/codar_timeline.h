// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Feeds the radar timeline from the CODAR heard stations. Each radar is one emitter, keyed "#<station id>", so two radars on the
// same centre stay two rows. Pure logic with no UI: the CODAR view and the tests call the same function.
#pragma once
#include "radar/radar_timeline.h"
#include "dect2/codar/codar_tel.h"
#include <map>
#include <string>
#include <vector>

namespace dect2::radar {

inline std::string codarKey(int stationId) { return "#" + std::to_string(stationId); }

// Records what is new since the last call: a station seen for the first time at its first sweep time, and every later advance of its
// last sweep time. A station with a measured sweep repetition is Constant (regular repetition); otherwise Unknown.
// lastFed holds the last sweep time already recorded for each station id.
inline void feedCodarStations(RadarTimeline& tl, std::map<int, double>& lastFed, const std::vector<dect2::CdStation>& stations) {
    for (const dect2::CdStation& s : stations) {
        const PriClass pri = s.periodSec > 0 ? PriClass::Constant : PriClass::Unknown;
        auto it = lastFed.find(s.id);
        if (it == lastFed.end()) {
            tl.hear(codarKey(s.id), s.band, s.firstSec, pri);
            it = lastFed.emplace(s.id, s.firstSec).first;
        }
        if (s.lastSec > it->second) {
            tl.hear(codarKey(s.id), s.band, s.lastSec, pri);
            it->second = s.lastSec;
        }
    }
}

} // namespace dect2::radar
