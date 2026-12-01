// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Analog TV: what the receiver must be set to for the app's own test signal. The test signal's "system" option (SynthConfig::modeOpt[0]:
// 0..12 broadcast systems, 13 NBTV AM, 14 NBTV FM, 15 FM-ATV) decides the modulation, the line count and the radio's rate class, so a saved
// receiver modulation never fights the synthetic source. Header only.
#pragma once
#include "dect2/source/source.h"

namespace dect2 {

struct AtvSynthRx {
    bool fm = false;        // FM video (FPV): the radio runs at 20 Msps, 18 MHz
    int nbtv = 0;           // 0 television, 1 NBTV on AM, 2 NBTV on narrow FM
    bool wide = false;      // system E: 14 MHz channel, 20 Msps
    int lines = 32;         // NBTV lines and pictures a second (the receiver's setNbtv)
    float fps = 12.5f;
    int modulation() const { return nbtv ? 1 + nbtv : fm ? 1 : 0; }   // AtvReceiver::setModulation
    // the radio must be reopened when this differs (another rate or bandwidth)
    int rateClass() const { return nbtv ? 0 : fm ? 1 : wide ? 2 : 0; }
};

inline AtvSynthRx atvRxForSynth(const SynthConfig& s) {
    AtvSynthRx r;
    const int so = s.modeOpt[0];
    r.fm = so == 15;
    r.nbtv = so == 13 ? 1 : so == 14 ? 2 : 0;
    r.wide = so == 8;
    if (r.nbtv) {
        r.lines = s.modeOpt[1] > 0 ? s.modeOpt[1] : 32;
        r.fps = s.modeVal[0] > 0 ? (float)s.modeVal[0] : 12.5f;
    }
    return r;
}

}  // namespace dect2
