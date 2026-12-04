// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Frequency helpers of the whole-span banks (wide_bank.h): small and dependency-free so the engine and the tests can use them.
#pragma once
#include <cmath>
#include <vector>

namespace dect2 {

// The nearest channel centre of the raster origin + k * step. A signal a few kHz off its channel (transmitter drift, a rig a little off frequency)
// is still that channel; one further than a quarter of the spacing from every centre sits on another raster (8.33 kHz in 25, a different offset)
// and keeps its measured frequency.
inline double snapToRaster(double hz, double origin, double step) {
    if (!(step > 0)) return hz;
    const double c = origin + std::round((hz - origin) / step) * step;
    return std::fabs(hz - c) <= 0.25 * step ? c : hz;
}

// The span's centre in absolute RF: the radio's LO plus the offset-tuning shift (offset tuning puts the LO offHz below the channel and the
// samples are mixed back by offHz, so the centre of the samples the bank sees is LO + offHz).
inline double wideSpanCentreHz(double radioLoHz, double offHz) { return radioLoHz + offHz; }

// A carrier's reported frequency (relative to the span centre), in this order (#757):
//  (a) the nearest KNOWN channel (frequency database / band plan, absolute Hz) within a quarter of the step: a real channel keeps its true
//      frequency whatever grid it sits on (P25 155.7525, PMR446 / dPMR446 on 6.25 kHz);
//  (b) else, when the dial (the span centre + gridOriginHz) is itself a known channel, the raster through the dial: the grid of that service;
//  (c) else, only as a last fallback, the absolute raster from 0 Hz (multiples of step in RF), once the span's absolute centre is known;
// with no known centre the raster through the span centre + gridOriginHz as before.
inline double wideReportedHz(double relHz, double centreHz, bool centreKnown, double gridOriginHz, double step,
                             const std::vector<double>& knownAbs = std::vector<double>()) {
    if (!(centreKnown && centreHz > 0)) return snapToRaster(relHz, gridOriginHz, step);
    if (step > 0) {
        const double abs = centreHz + relHz, dial = centreHz + gridOriginHz;
        double best = 0, d = 1e18; bool dialKnown = false;
        for (double f : knownAbs) {
            const double e = std::fabs(abs - f);
            if (e < d) { d = e; best = f; }
            if (std::fabs(dial - f) <= 0.25 * step) dialKnown = true;
        }
        if (d <= 0.25 * step) return best - centreHz;                       // (a)
        if (dialKnown) return snapToRaster(relHz, gridOriginHz, step);      // (b)
    }
    return snapToRaster(centreHz + relHz, 0.0, step) - centreHz;            // (c)
}

} // namespace dect2
