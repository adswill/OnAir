// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Adaptive channel low-pass for the voice receivers: once a carrier is locked, the pass band follows the measured carrier offset, so a radio
// that is off-centre is not clipped by a filter that was designed for a perfectly tuned one.
#pragma once
#include <algorithm>
#include <cmath>

namespace dect2 {

constexpr double kAdaptChanMarginHz = 300.0;     // the pass band keeps this much room beyond the signal and the offset
constexpr double kAdaptChanBelowHz = 1000.0;     // the pass band never narrows more than this below the fixed design
constexpr double kAdaptChanAboveHz = 2500.0;     // ... and never widens more than this above it

struct ChanBand {
    double pass = 0, stop = 0;                   // Hz
};

// Pass band for a signal of half width halfWidthHz whose carrier is offsetHz off the centre: halfWidth + |offset| + margin, clamped to the
// window around the fixed design (basePassHz). The stop band keeps the fixed transition width (baseStopHz - basePassHz).
inline ChanBand adaptiveChanBand(double basePassHz, double baseStopHz, double halfWidthHz, double offsetHz, bool locked) {
    if (!locked) return {basePassHz, baseStopHz};
    const double lo = basePassHz - kAdaptChanBelowHz, hi = basePassHz + kAdaptChanAboveHz;
    const double pass = std::clamp(halfWidthHz + std::fabs(offsetHz) + kAdaptChanMarginHz, lo, hi);
    return {pass, pass + (baseStopHz - basePassHz)};
}

// The filter is designed again only when the measured offset has moved by more than the margin since the last design.
inline bool adaptiveChanNeedsRedesign(double designedOffsetHz, double offsetHz) {
    return std::fabs(offsetHz - designedOffsetHz) > kAdaptChanMarginHz;
}

}  // namespace dect2
