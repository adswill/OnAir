// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors
#pragma once
#include <cmath>

// Whether a live LimeSDR retune from the calibrated frequency calLo to f needs a new DC offset and I/Q balance calibration.
// Normal: after a move of more than a tenth of calLo, or across the LNA crossover (the input changes there).
// Scan mode (a scanner hops often): only across the crossover, the band edge; the calibration from the start holds for the other hops.
// calLo <= 0 means no calibration has been made yet, so nothing is redone here.
inline bool limeRecalNeeded(double f, double calLo, double crossoverHz, bool scanMode) {
    if (calLo <= 0) return false;
    const bool acrossInput = (f >= crossoverHz) != (calLo >= crossoverHz);
    if (scanMode) return acrossInput;
    return std::fabs(f - calLo) > 0.1 * calLo || acrossInput;
}
