// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// HFDL map and aircraft list: "Remove after". An aircraft not heard for the chosen time is taken off the map and the list, and the
// screen counts the removals. Pure (no ImGui, no telemetry types): hfdl_ui.cpp feeds it the last-heard times, the test drives it.
#pragma once
#include <cstdint>
#include <set>
#include <vector>

namespace hfdlexpire {

// the choices of the combo, in minutes; 0 is "Never" (the list keeps every aircraft, as before this option)
inline constexpr int kChoices[] = {0, 10, 20, 30, 60};
inline constexpr int kChoiceCount = 5;

// a stored value that is not one of the choices reads as "Never"
inline int clampMinutes(long v) {
    for (int c : kChoices) if (v == c) return c;
    return 0;
}

// one aircraft: its key and the time (seconds, the telemetry clock) it was last heard
struct Seen { uint32_t key; double lastHeardSec; };

// the removal state, kept by the screen between frames
struct State {
    std::set<uint32_t> hidden;   // the aircraft removed now; one that is heard again comes back
    long removed = 0;            // running count: each removal counts once (an aircraft heard again and gone quiet again counts again)
};

// one frame: an aircraft is removed when minutes > 0 and it was last heard more than minutes ago. Changing the choice to Never brings
// every aircraft back and keeps the count. Returns the number of aircraft removed by this call.
inline long update(State& st, const std::vector<Seen>& seen, double nowSec, int minutes) {
    if (minutes <= 0) { st.hidden.clear(); return 0; }
    const double limit = minutes * 60.0;
    std::set<uint32_t> now;
    long fresh = 0;
    for (const Seen& s : seen) {
        if (nowSec - s.lastHeardSec <= limit) continue;
        now.insert(s.key);
        if (!st.hidden.count(s.key)) fresh++;
    }
    st.hidden.swap(now);
    st.removed += fresh;
    return fresh;
}

// true when the aircraft is off the map and the list
inline bool isHidden(const State& st, uint32_t key) { return st.hidden.count(key) != 0; }

}  // namespace hfdlexpire
