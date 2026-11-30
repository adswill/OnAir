// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// General receiver: the name of the memory or known frequency nearest a frequency, within a tolerance. Plain logic (no ImGui, no App):
// the waterfall readout asks for it under the mouse, and tests/app/test_general_names.cpp drives it.
#pragma once

#include <string>
#include <vector>

namespace gennames {

struct NamedMhz {
    double mhz = 0;
    std::string name;
};

// The name of the entry nearest to mhz, when it lies within tolMhz of it; empty when none does (or the list is empty).
inline std::string nearestName(const std::vector<NamedMhz>& list, double mhz, double tolMhz) {
    const NamedMhz* best = nullptr;
    double bestDist = 0;
    for (const NamedMhz& e : list) {
        const double d = e.mhz > mhz ? e.mhz - mhz : mhz - e.mhz;
        if (d > tolMhz) continue;
        if (!best || d < bestDist) { best = &e; bestDist = d; }
    }
    return best ? best->name : std::string();
}

}  // namespace gennames
