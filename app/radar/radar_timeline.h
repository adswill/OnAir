// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Radar timeline model: the emitters heard so far, each with its band, first and last time heard and a pulse repetition interval
// class. Pure logic with no UI, so the timeline view and the tests share one definition of "first heard" and "last heard".
#pragma once
#include <string>
#include <vector>

namespace dect2::radar {

enum class PriClass { Unknown, Constant, Staggered, Jittered };

struct RadarEmitter {
    std::string key;            // what the emitter is known by (its frequency or a label)
    std::string band;           // band the emitter was first heard in
    double firstHeard = 0;      // seconds, the earliest time it was heard
    double lastHeard = 0;       // seconds, the latest time it was heard
    PriClass pri = PriClass::Unknown;
    int hits = 0;               // how many times it was heard
};

class RadarTimeline {
public:
    // Records one hearing of the emitter at time t (seconds). A new key starts with first = last = t. A known key keeps its first
    // time (moved earlier only if t is earlier) and moves its last time to t when t is later. A known PRI class is replaced only by a known one.
    void hear(const std::string& key, const std::string& band, double t, PriClass pri = PriClass::Unknown);

    // The emitter with this key, or nullptr when it has not been heard.
    const RadarEmitter* find(const std::string& key) const;

    const std::vector<RadarEmitter>& emitters() const { return emitters_; }
    size_t size() const { return emitters_.size(); }
    void clear() { emitters_.clear(); }

private:
    std::vector<RadarEmitter> emitters_;
};

} // namespace dect2::radar
