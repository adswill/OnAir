// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// CODAR / HF ocean radar: plain spherical geometry for drawing radial vectors on a map. A vector starts at a site, runs along a true
// bearing (degrees clockwise from north) and its arrow length follows the speed. Pure functions, no state, no map or UI code.
#pragma once
#include <cmath>

namespace dect2::codar::geo {

constexpr double kEarthRadiusKm = 6371.0088;

struct LatLon { double lat = 0, lon = 0; };   // degrees, north and east positive

// The point range km away along bearing deg from `from` (great circle, spherical Earth). Longitude is kept in [-180, 180).
inline LatLon destination(LatLon from, double bearingDeg, double rangeKm) {
    const double d = rangeKm / kEarthRadiusKm;
    const double br = bearingDeg * M_PI / 180.0;
    const double la1 = from.lat * M_PI / 180.0, lo1 = from.lon * M_PI / 180.0;
    const double la2 = std::asin(std::sin(la1) * std::cos(d) + std::cos(la1) * std::sin(d) * std::cos(br));
    const double lo2 = lo1 + std::atan2(std::sin(br) * std::sin(d) * std::cos(la1), std::cos(d) - std::sin(la1) * std::sin(la2));
    double lonDeg = std::fmod(lo2 * 180.0 / M_PI + 540.0, 360.0) - 180.0;
    return {la2 * 180.0 / M_PI, lonDeg};
}

// Great-circle distance in km (haversine)
inline double distanceKm(LatLon a, LatLon b) {
    const double la1 = a.lat * M_PI / 180.0, la2 = b.lat * M_PI / 180.0;
    const double dla = la2 - la1, dlo = (b.lon - a.lon) * M_PI / 180.0;
    const double h = std::sin(dla / 2) * std::sin(dla / 2) + std::cos(la1) * std::cos(la2) * std::sin(dlo / 2) * std::sin(dlo / 2);
    return 2.0 * kEarthRadiusKm * std::atan2(std::sqrt(h), std::sqrt(1.0 - h));
}

// Initial true bearing in degrees [0, 360) from a to b
inline double bearingTo(LatLon a, LatLon b) {
    const double la1 = a.lat * M_PI / 180.0, la2 = b.lat * M_PI / 180.0;
    const double dlo = (b.lon - a.lon) * M_PI / 180.0;
    const double y = std::sin(dlo) * std::cos(la2);
    const double x = std::cos(la1) * std::sin(la2) - std::sin(la1) * std::cos(la2) * std::cos(dlo);
    return std::fmod(std::atan2(y, x) * 180.0 / M_PI + 360.0, 360.0);
}

// Arrow length in km for a speed: speed x kmPerUnit, clamped to maxKm. Zero for a speed that is not positive (or NaN), so no arrow is drawn.
inline double arrowKm(double speed, double kmPerUnit, double maxKm) {
    if (!(speed > 0) || !(kmPerUnit > 0)) return 0;
    const double v = speed * kmPerUnit;
    return v < maxKm ? v : maxKm;
}

// Tip of a radial vector: from the site along the bearing, as long as the speed says (see arrowKm)
inline LatLon vectorTip(LatLon site, double bearingDeg, double speed, double kmPerUnit, double maxKm) {
    return destination(site, bearingDeg, arrowKm(speed, kmPerUnit, maxKm));
}

} // namespace dect2::codar::geo
