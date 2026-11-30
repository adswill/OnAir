// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Moon echo (EME) geometry, pure functions: the Moon's azimuth and elevation at a station, its topocentric distance, the range rate
// (how fast the path shortens) and the echo Doppler at a tuned frequency. Built on the hydrogen-line toolkit's Moon position
// (Meeus ch. 47, low precision) and its horizontal coordinates; rise and set come from hl::events.
// Geometric only: no light-time, no aberration, no libration. Sign: approachKms > 0 when the path is shortening, and the echo
// shift dopplerHz = 2 f approach / c is then positive (received frequency above the tuned one).
#pragma once
#include "dect2/astro/hline.h"
#include <cmath>

namespace dect2 {
namespace astro {
namespace eme {

constexpr double kLightKms = 299792.458;          // speed of light, km/s
constexpr double kOmegaEarth = 7.2921150e-5;     // Earth's sidereal rotation, rad/s
constexpr double kRefrRiseDeg = -0.5667;         // Moon rise / set altitude used by the hydrogen-line toolkit (refraction + semidiameter)

struct Station { double latDeg = 0, lonEastDeg = 0; };

struct MoonState {
    hl::Hor hor;               // azimuth from north through east, elevation (topocentric, parallax included)
    double distKm = 0;         // station to Moon
    double approachKms = 0;    // closing speed of the path, km/s (positive = getting shorter)
    double dopplerHz = 0;      // two-way echo shift at the tuned frequency: 2 f approach / c
};

// station position (km) in the equatorial frame of the date, WGS84 ellipsoid, height 0
inline void stationEci(const Station& s, double jd, double r[3]) {
    const double a = 6378.137, f = 1.0 / 298.257223563, e2 = f * (2.0 - f);
    const double deg = std::acos(-1.0) / 180.0;
    const double phi = s.latDeg * deg, theta = hl::lmstDeg(jd, s.lonEastDeg) * deg;
    const double n = a / std::sqrt(1.0 - e2 * std::sin(phi) * std::sin(phi));
    r[0] = n * std::cos(phi) * std::cos(theta);
    r[1] = n * std::cos(phi) * std::sin(theta);
    r[2] = n * (1.0 - e2) * std::sin(phi);
}

// geocentric Moon position (km) in the equatorial frame of the date
inline void moonEci(double jd, double r[3]) {
    double d = 0;
    const hl::Eq e = hl::bodyPosition(hl::Body::Moon, jd, hl::Eq{}, &d);
    const double deg = std::acos(-1.0) / 180.0;
    const double ra = e.raDeg * deg, dec = e.decDeg * deg;
    r[0] = d * std::cos(dec) * std::cos(ra);
    r[1] = d * std::cos(dec) * std::sin(ra);
    r[2] = d * std::sin(dec);
}

// Moon at the station at jd: direction, distance, closing speed and echo Doppler at freqHz. The Moon's velocity is a central difference
// over 30 s; the station moves with the Earth's rotation (omega x r).
inline MoonState moonEcho(const Station& s, double jd, double freqHz) {
    MoonState m;
    m.hor = hl::bodyHorizontal(hl::Body::Moon, jd, s.latDeg, s.lonEastDeg, hl::Eq{});
    const double dt = 30.0 / 86400.0;
    double rm[3], rs[3], rp[3], rq[3];
    moonEci(jd, rm);
    stationEci(s, jd, rs);
    moonEci(jd + dt, rp);
    moonEci(jd - dt, rq);
    const double rho[3] = {rm[0] - rs[0], rm[1] - rs[1], rm[2] - rs[2]};
    const double dist = std::sqrt(rho[0] * rho[0] + rho[1] * rho[1] + rho[2] * rho[2]);
    const double vm[3] = {(rp[0] - rq[0]) / 60.0, (rp[1] - rq[1]) / 60.0, (rp[2] - rq[2]) / 60.0};   // km/s (60 s between the samples)
    const double vs[3] = {-kOmegaEarth * rs[1], kOmegaEarth * rs[0], 0.0};
    double rdot = 0;
    for (int i = 0; i < 3; i++) rdot += rho[i] * (vm[i] - vs[i]);
    m.distKm = dist;
    m.approachKms = -rdot / dist;
    m.dopplerHz = 2.0 * freqHz * m.approachKms / kLightKms;
    return m;
}

// the next moonrise and moonset from jd0 (within 24 h; the flags say which happened)
inline hl::Transit moonEvents(const Station& s, double jd0) {
    return hl::events(hl::Body::Moon, jd0, s.latDeg, s.lonEastDeg, hl::Eq{}, kRefrRiseDeg);
}

} // namespace eme
} // namespace astro
} // namespace dect2
