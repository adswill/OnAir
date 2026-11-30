// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#pragma once
// Does changing mode need the radio opened again? Pure: tests/app/test_mode_switch.cpp.
// The mode menu's General entry and "Back to listening" from a decoder retune the running radio when it can keep its sample rate.
// ModeTuning fields behind the inputs: sampleRate (via the app's rate choice), minSampleRate, basebandHz, tuneOffsetHz (the centre).
#include <cmath>

namespace modeswitch {

struct Input {
    bool running = false;          // the receiver is running
    bool liveRetune = false;       // the radio can change its centre while streaming (not a file, sound card or Hamlib rig)
    bool generalInvolved = false;  // the old or the new mode is General: only these switches go the live way
    bool sameRadio = true;         // My station kept the same radio for the new mode
    double curRateHz = 0;          // the rate the radio runs at now
    double newRateHz = 0;          // the rate the radio delivers for the new mode (its own rate, or the user's choice)
    double newMinRateHz = 0;       // ModeTuning::minSampleRate / minSampleRateFor of the new mode
    double curBasebandHz = 0, newBasebandHz = 0;   // the radio's analogue filter (0 = automatic)
    double newCenterHz = 0;        // the centre the new mode wants (its frequency plus ModeTuning::tuneOffsetHz)
    double radioMinHz = 0, radioMaxHz = 0;         // the radio's tuning range, 0 = not known
};

// true: stop and open the radio again; false: retune only (the mode, the centre and the filter change on the running radio)
inline bool restartNeeded(const Input& in) {
    if (!in.running || !in.liveRetune || !in.generalInvolved || !in.sameRadio) return true;
    if (in.curRateHz <= 0 || std::fabs(in.newRateHz - in.curRateHz) >= 1) return true;   // another rate: the radio is opened at it
    if (in.curRateHz < in.newMinRateHz) return true;                                     // the receiver cannot work at this rate
    if (std::fabs(in.newBasebandHz - in.curBasebandHz) >= 1) return true;                // another analogue filter
    if (in.radioMaxHz > 0 && (in.newCenterHz < in.radioMinHz || in.newCenterHz > in.radioMaxHz)) return true;   // outside what the radio tunes
    return false;
}

}  // namespace modeswitch
