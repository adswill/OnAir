// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Pure logic behind kit::warnLine / kit::warnFlush: a panel queues its warning lines during a frame and
// only the highest-priority one is drawn. No ImGui here, so the rule is testable.
#pragma once
#include <string>
#include <vector>

namespace kit::warnq {

struct Line {
    int prio = 0;          // higher wins
    std::string text;
};

// The line to draw: the highest priority; on a tie the one queued first. nullptr when the queue is empty.
inline const Line* pick(const std::vector<Line>& q) {
    const Line* best = nullptr;
    for (const Line& l : q)
        if (!best || l.prio > best->prio) best = &l;
    return best;
}

}  // namespace kit::warnq
