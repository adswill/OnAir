// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The group of an uplink interrogator row (Mode S, Mode A/C or both), worked out from the counts the row already keeps.
// Pure: no receiver state, no UI.
#pragma once
#include "dect2/uplink/uplink_tel.h"

namespace dect2 {

enum class UplinkGroup { ModeS, ModeAC, Both };

// Mode S evidence: a Mode S interrogator (kind 0) or any all-call / roll-call counted on it.
// Mode A/C evidence: a Mode A/C interrogation row (kind 1), an intermode all-call (kind 2), or any Mode A, Mode C or intermode count.
// A row with both kinds of evidence is Both; with neither kind (not reachable from the receiver) it reads as Mode A/C.
inline UplinkGroup uplinkGroup(const UplinkInterrogator& i) {
    const bool s = i.kind == 0 || i.allCalls + i.rollCalls > 0;
    const bool ac = i.kind != 0 || i.modeA + i.modeC + i.intermode > 0;
    if (s && ac) return UplinkGroup::Both;
    return s ? UplinkGroup::ModeS : UplinkGroup::ModeAC;
}

inline const char* uplinkGroupName(UplinkGroup g) {
    switch (g) {
        case UplinkGroup::ModeS: return "Mode S";
        case UplinkGroup::ModeAC: return "Mode A/C";
        case UplinkGroup::Both: return "Both";
    }
    return "";
}

}  // namespace dect2
