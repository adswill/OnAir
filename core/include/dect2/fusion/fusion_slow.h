// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Yaesu Fusion slow data as hex: the chunks received so far, in order, "--" for a chunk not received. Pure, for tests.
#pragma once
#include <string>

namespace dect2::fusion {

inline std::string slowHexJoin(const std::string (&hex)[13], const bool (&have)[13]) {
    int last = -1;
    for (int i = 0; i < 13; i++) if (have[i]) last = i;
    std::string s;
    for (int i = 0; i <= last; i++) {
        if (i) s += " | ";
        s += have[i] ? hex[i] : std::string("--");
    }
    return s;
}

} // namespace dect2::fusion
