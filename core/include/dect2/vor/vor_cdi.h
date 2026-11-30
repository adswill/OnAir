// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// VOR course deviation (CDI, as in an aircraft): the measured radial against a selected OBS course. Pure maths, no ImGui.
// Deviation = radial minus OBS, wrapped to -180 .. 180. Full scale is +-10 deg. TO / FROM: TO when the radial is within 90 deg
// of the reciprocal of the OBS course (|deviation| >= 90, the boundary counts as TO), else FROM.
#pragma once
#include "dect2/vor/vor_tel.h"
#include <algorithm>
#include <cmath>

namespace dect2 {

constexpr double kVorCdiFullScaleDeg = 10.0;

struct VorCdi {
    double deviationDeg = 0;   // radial minus OBS course, -180 .. 180 (not clamped)
    double needle = 0;         // needle position: -1 (full scale left) .. +1 (full scale right), clamped
    bool to = false;           // true: TO the station, false: FROM the station
};

// radialDeg: magnetic bearing FROM the station; obsDeg: the selected course (any value, wrapped to 0 .. 360)
inline VorCdi vorCdi(double radialDeg, double obsDeg) {
    const double obs = navWrap360(obsDeg);
    double d = navWrap360(radialDeg - obs);   // 0 .. 360
    if (d > 180) d -= 360;                    // -180 .. 180
    VorCdi c;
    c.deviationDeg = d;
    c.needle = std::clamp(d / kVorCdiFullScaleDeg, -1.0, 1.0);
    c.to = std::fabs(d) >= 90;
    return c;
}

}  // namespace dect2
