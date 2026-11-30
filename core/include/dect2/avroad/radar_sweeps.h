// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Weather radar: the peak level of each sweep, kept for the sweep-peak chart. A sweep whose peak steps up by kNewVolumeDb over the one before starts a new volume.
#pragma once
#include "dect2/avroad/avroad_tel.h"
#include <cstddef>
#include <deque>

namespace dect2::avroad {

class SweepSeries {
public:
    static constexpr size_t kKeep = 200;          // the last sweeps: about 20 minutes at a 6 s rotation
    static constexpr float kNewVolumeDb = 2.5f;
    // Adds one sweep; returns true when it starts a new volume.
    bool push(double timeSec, float peakDb) {
        const bool newVolume = have_ && peakDb - last_ > kNewVolumeDb;
        have_ = true;
        last_ = peakDb;
        s_.push_back({timeSec, peakDb, newVolume});
        if (s_.size() > kKeep) s_.pop_front();
        return newVolume;
    }
    void clear() { s_.clear(); have_ = false; last_ = 0; }
    const std::deque<AvRoadSweep>& sweeps() const { return s_; }
private:
    std::deque<AvRoadSweep> s_;
    bool have_ = false;
    float last_ = 0;
};

} // namespace dect2::avroad
