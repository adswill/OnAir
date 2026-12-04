// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Frequency helpers of the whole-span banks (wide_bank.h): small and dependency-free so the engine and the tests can use them.
#pragma once
#include <cmath>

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

// A carrier's reported frequency (relative to the span centre): snapped to the ABSOLUTE channel raster (multiples of step in RF) when the
// span's absolute centre is known (#757: a raster through the dial put every row off the real channel grid whenever the dial was not a
// channel centre); otherwise the raster through the span centre + gridOriginHz as before.
inline double wideReportedHz(double relHz, double centreHz, bool centreKnown, double gridOriginHz, double step) {
    if (centreKnown && centreHz > 0) return snapToRaster(centreHz + relHz, 0.0, step) - centreHz;
    return snapToRaster(relHz, gridOriginHz, step);
}

} // namespace dect2
