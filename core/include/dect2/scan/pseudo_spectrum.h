// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The Hunt pseudo-spectrum scale (pure code): every point is shown as dB above its range's learned floor and clipped to one shared scale,
// so all ranges sit on the same height and share one threshold line. The view draws what these return; nothing here touches the radio.
#pragma once
#include <algorithm>
#include <cmath>
#include <limits>

#include "dect2/scan/trace.h"

namespace dect2 {
namespace scan {

struct PseudoScale {
    double scaleDb = 30;      // dB above the floor that reaches the top of the view
    double thresholdDb = 10;  // dB above the floor of the shared threshold line
};

// dB above the floor (NaN stays NaN)
inline double pseudoAboveFloor(double db, double floorDb) { return std::isnan(db) ? db : db - floorDb; }

// height of a point as a fraction of the view: 0 at the floor, 1 at scaleDb and above; NaN stays NaN
inline double pseudoFraction(double db, double floorDb, const PseudoScale& s = PseudoScale()) {
    const double above = pseudoAboveFloor(db, floorDb);
    if (std::isnan(above) || s.scaleDb <= 0) return std::numeric_limits<double>::quiet_NaN();
    return std::clamp(above / s.scaleDb, 0.0, 1.0);
}

// the shared threshold line as a fraction of the view height
inline double pseudoThresholdFraction(const PseudoScale& s = PseudoScale()) {
    return s.scaleDb > 0 ? std::clamp(s.thresholdDb / s.scaleDb, 0.0, 1.0) : 0.0;
}

// dB above the floor at a frequency of a sweep, NaN when the frequency is outside the range or not swept yet
inline double pseudoLevelAt(const TraceSnapshot& sn, double hz) {
    const size_t n = sn.db.size();
    if (n == 0 || hz < sn.loHz || hz > sn.hiHz || sn.hiHz <= sn.loHz) return std::numeric_limits<double>::quiet_NaN();
    const size_t j = std::min(n - 1, (size_t)((hz - sn.loHz) / (sn.hiHz - sn.loHz) * (double)n));
    return pseudoAboveFloor(sn.db[j], sn.floorDb);
}

}  // namespace scan
}  // namespace dect2
