// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Start as a receiver (4.9): the Settings choice "Open in" (the mode of the last run, Listen (General), or the decoder) and what a start does with it.
// Pure logic, no ImGui and no App: tested by tests/app/test_setup.cpp. The App side is in ui/first_start.cpp.
#pragma once
#include <string>
#include "setup_logic.h"

namespace startopen {

// Settings > General > Open in. The value is the index of the choice. 0 is the default of every profile saved before 4.9.
enum Open { OpenLastMode = 0, OpenGeneral = 1, OpenDecoder = 2, OpenCount = 3 };
inline int choiceOf(long saved) { return (saved >= 0 && saved < OpenCount) ? (int)saved : (int)OpenLastMode; }

// What the start does with the mode.
enum class Plan { Saved, General, GeneralFm, Decoder };
//  - a fixed start-up mode (Settings > Start-up mode) always wins: Saved
//  - Listen (General) on a profile whose setup was never finished (fresh) with a radio: GeneralFm, the General receiver on the FM band
//    (the region's FM start); a fresh profile without a radio keeps the saved mode, the listen wizard decides
//  - Listen (General) on a finished profile: General, where General was left
//  - the decoder: the saved mode, never General (the caller opens the FM receiver when the saved mode is General)
inline Plan plan(int open, bool setupDone, bool hasRadio, bool pinned) {
    if (pinned) return Plan::Saved;
    if (open == OpenGeneral) {
        if (setupDone) return Plan::General;
        return hasRadio ? Plan::GeneralFm : Plan::Saved;
    }
    if (open == OpenDecoder) return Plan::Decoder;
    return Plan::Saved;
}

// The setup wizard starts its first ticked interest's mode. When that is FM and Open in is Listen (General) with a radio, the start is
// the General receiver on the FM band instead of the FM decoder.
inline bool wizardGeneralFm(int open, const std::string& startModeId, bool hasRadio) {
    return open == OpenGeneral && hasRadio && startModeId == "fm";
}

// A fresh profile's first start writes these two defaults (only when the key is not saved yet).
inline int freshOpen() { return OpenGeneral; }
inline bool freshAutoBand() { return true; }

// The FM band start of a region: the country's (the EU when the code is EU); the generic table when the code is unknown.
inline double fmMhzOf(const std::string& countryCode) {
    const setup::Derived d = setup::derive(setup::countryOrEu(countryCode), 0, 0, false);
    return setup::regionDefaults(d).fmMhz;
}

}  // namespace startopen
