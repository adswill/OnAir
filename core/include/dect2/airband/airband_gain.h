// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Automatic gain profile for the airband mode: the channels are AM voice bursts on mostly idle carriers, so the headroom is judged from the
// peak hold (not the average of the band), strong ground stations keep headroom, and the gain comes back up slowly. An overload still
// lowers the gain at once (the controller's overload path is unchanged). Plain logic, so it is tested on its own
// (tests/airband/test_airband_gain.cpp).
#pragma once
#include <algorithm>
#include "dect2/source/autogain.h"

namespace dect2::airband {

inline void applyAirbandGainProfile(ag::ModeTarget& t) {
    t.usePeakHold = true;                                // AM bursts: the 2 s peak hold decides the headroom
    t.headroomDb = std::max(t.headroomDb, 12.0);         // room for a strong ground station next to a weak aircraft
    t.minHeadroomDb = std::max(t.minHeadroomDb, 8.0);
    t.maxStepDb = std::min(t.maxStepDb, 2.0);            // slow release: the gain rises in small steps
    t.why = "airband: AM bursts on mostly idle channels; the gain follows the strongest carrier with headroom for strong ground stations";
}

}   // namespace dect2::airband
