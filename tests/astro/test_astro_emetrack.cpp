// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Moon echo geometry (astro/eme.h): transit azimuth and elevation at a known station against the Moon's declination (Meeus 47.a date,
// Boston as in Meeus 15.a), the range rate against a finite difference of the topocentric distance, the echo Doppler formula and its
// scaling with frequency, and the rise altitude.
#include "dect2/astro/eme.h"
#include <cmath>
#include <cstdio>
using namespace dect2::astro;
#include "../common/test_util.h"

int main() {
    const eme::Station boston{42.3333, -71.0833};
    const double jd0 = 2448724.5;   // 1992 Apr 12 0h, Meeus 47.a
    const double f144 = 144e6, f1296 = 1296e6;

    // ---- transit: the Moon culminates south of the zenith at Boston (dec 13.8 < lat 42.3): azimuth 180, elevation 90 - (lat - dec)
    {
        const hl::Transit t = eme::moonEvents(boston, jd0);
        CHECK(t.transits, "no lunar transit within 24 h");
        if (t.transits) {
            const eme::MoonState m = eme::moonEcho(boston, t.transitJd, f144);
            const hl::Eq e = hl::bodyPosition(hl::Body::Moon, t.transitJd, hl::Eq{});
            const double expAz = e.decDeg < boston.latDeg ? 180.0 : 0.0;
            const double dAz = std::fmod(m.hor.azDeg - expAz + 540.0, 360.0) - 180.0;
            const double expEl = 90.0 - std::fabs(boston.latDeg - e.decDeg);
            CHECK(std::fabs(dAz) < 0.5, "transit azimuth %.3f expected %.1f", m.hor.azDeg, expAz);
            CHECK(std::fabs(m.hor.elDeg - expEl) < 1.0, "transit elevation %.3f expected about %.3f", m.hor.elDeg, expEl);
            CHECK(std::fabs(m.hor.elDeg - t.transitElDeg) < 0.05, "transit elevation %.3f vs events %.3f", m.hor.elDeg, t.transitElDeg);
        }
        // ---- next moonrise: the altitude there is the rise altitude used for the events
        if (t.rises && t.riseJd > 0) {
            const eme::MoonState r = eme::moonEcho(boston, t.riseJd, f144);
            CHECK(std::fabs(r.hor.elDeg - eme::kRefrRiseDeg) < 0.01, "rise altitude %.4f", r.hor.elDeg);
            CHECK(t.riseJd >= jd0 && t.riseJd <= jd0 + 1.0, "rise outside 24 h: %.4f", t.riseJd - jd0);
        }
    }

    // ---- range rate against the finite difference of the topocentric distance (10 s either side), every 3 h for a day
    for (int k = 0; k < 8; k++) {
        const double jd = jd0 + k * 0.125;
        const double h = 10.0 / 86400.0;
        const eme::MoonState a = eme::moonEcho(boston, jd + h, f144);
        const eme::MoonState b = eme::moonEcho(boston, jd - h, f144);
        const eme::MoonState c = eme::moonEcho(boston, jd, f144);
        const double dDist = (a.distKm - b.distKm) / 20.0;   // km/s, positive when receding
        CHECK(std::fabs(-dDist - c.approachKms) < 0.05, "k %d approach %.4f vs finite difference %.4f km/s", k, c.approachKms, -dDist);
        CHECK(std::fabs(c.approachKms) < 0.6, "k %d approach %.4f km/s out of range", k, c.approachKms);
        CHECK(c.distKm > 3.5e5 && c.distKm < 4.1e5, "k %d distance %.0f km", k, c.distKm);
    }

    // ---- echo Doppler: 2 f v / c, and linear in frequency (1296 MHz is nine times 144 MHz)
    {
        const double jd = jd0 + 0.3;
        const eme::MoonState m144 = eme::moonEcho(boston, jd, f144);
        const eme::MoonState m1296 = eme::moonEcho(boston, jd, f1296);
        CHECK(std::fabs(m144.dopplerHz - 2.0 * f144 * m144.approachKms / 299792.458) < 1e-6, "doppler %.6f Hz", m144.dopplerHz);
        CHECK(std::fabs(m1296.dopplerHz - 9.0 * m144.dopplerHz) < 1e-6, "1296 MHz doppler %.6f vs nine times %.6f", m1296.dopplerHz, m144.dopplerHz);
        CHECK(std::fabs(m144.dopplerHz) < 600.0, "144 MHz doppler %.1f Hz out of range", m144.dopplerHz);
    }

    return testSummary("astro_emetrack");
}
