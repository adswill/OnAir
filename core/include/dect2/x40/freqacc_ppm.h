// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The ppm arithmetic of the carrier frequency accuracy meter's "Use as ppm correction" button (pure; tests/x40/test_ppmapply.cpp).
#pragma once
#include <algorithm>
#include <cmath>

namespace dect2 {
namespace ppmapply {

constexpr double kMinPpm = -200, kMaxPpm = 200;   // the range of the radios' "ppm" setting (ppmSetting in core/src/source/source.cpp)
constexpr int kMinReadings = 10;                  // readings the meter averages before its value counts as settled
constexpr double kMaxScatterPpm = 0.2;            // scatter of the last readings (ppm of the tuned frequency) a settled value may have

// The meter's error in ppm of the tuned frequency: a carrier above the tuned frequency reads positive. False without a tuned frequency.
inline bool meterPpm(double offsetHz, double centreHz, double& ppm) {
    if (!(centreHz > 0) || !std::isfinite(offsetHz)) return false;
    ppm = offsetHz / centreHz * 1e6;
    return true;
}

// The "ppm" setting to write: the one in use minus the meter's error. A radio whose clock runs fast by p (its "ppm" setting is p) shows a carrier
// below its frequency by p, so a carrier that reads -2 ppm means the clock is 2 ppm fast and the setting goes up by 2. With the setting already in
// use, the reading is taken with that correction in place, so the new value is the old one plus the remaining error with the sign reversed.
// Rounded to 0.01 ppm and kept in the setting's range.
inline bool correctionPpm(double currentPpm, double offsetHz, double centreHz, double& out) {
    double m = 0;
    if (!meterPpm(offsetHz, centreHz, m) || !std::isfinite(currentPpm)) return false;
    const double v = std::round((currentPpm - m) * 100.0) / 100.0;
    out = std::max(kMinPpm, std::min(kMaxPpm, v));
    return true;
}

// Whether the reading may be written: the carrier is there, at least kMinReadings readings, and their scatter is within kMaxScatterPpm.
inline bool settled(bool carrier, int readings, double scatterHz, double centreHz) {
    double s = 0;
    if (!carrier || readings < kMinReadings || !meterPpm(std::fabs(scatterHz), centreHz, s)) return false;
    return s <= kMaxScatterPpm;
}

} // namespace ppmapply
} // namespace dect2
