// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Moon echo panel numbers (astro/eme_panel.h): the epoch and Julian date convert both ways, the panel's Moon direction and echo Doppler
// follow the tuned frequency, and the next moonrise and moonset fall within the 24 h after the given time.
#include "dect2/astro/eme_panel.h"
#include <cmath>
#include <cstdio>
using namespace dect2::astro;
#include "../common/test_util.h"

int main() {
    const eme::Station boston{42.3333, -71.0833};
    const double now = 1800000000.0;   // Unix seconds, 2027-01-15

    CHECK(std::fabs(eme::unixToJd(0.0) - 2440587.5) < 1e-9, "unix epoch JD %.6f", eme::unixToJd(0.0));
    CHECK(std::fabs(eme::jdToUnix(eme::unixToJd(now)) - now) < 1e-3, "round trip %.3f", eme::jdToUnix(eme::unixToJd(now)));

    const eme::Panel p144 = eme::panel(boston, now, 144e6);
    const eme::Panel p432 = eme::panel(boston, now, 432e6);
    CHECK(p144.moon.hor.elDeg >= -90 && p144.moon.hor.elDeg <= 90, "elevation %.2f", p144.moon.hor.elDeg);
    CHECK(p144.moon.hor.azDeg >= 0 && p144.moon.hor.azDeg < 360, "azimuth %.2f", p144.moon.hor.azDeg);
    CHECK(p144.moon.distKm > 3.5e5 && p144.moon.distKm < 4.1e5, "distance %.0f km", p144.moon.distKm);
    CHECK(std::fabs(p432.moon.dopplerHz - 3.0 * p144.moon.dopplerHz) < 1e-6,
          "432 MHz doppler %.6f vs three times 144 MHz %.6f", p432.moon.dopplerHz, p144.moon.dopplerHz);
    CHECK(std::fabs(p144.moon.dopplerHz) < 600.0, "144 MHz doppler %.1f Hz", p144.moon.dopplerHz);
    CHECK(std::fabs(p144.moon.hor.azDeg - eme::moonEcho(boston, eme::unixToJd(now), 144e6).hor.azDeg) < 1e-9, "panel direction differs from moonEcho");

    // the Moon rises and sets about once a day, so at least one of the two falls in the next 24 h
    CHECK(p144.riseOk || p144.setOk, "no moonrise or moonset within 24 h");
    if (p144.riseOk) CHECK(p144.riseUnix > now && p144.riseUnix <= now + 86400.0, "rise %.0f s after now", p144.riseUnix - now);
    if (p144.setOk) CHECK(p144.setUnix > now && p144.setUnix <= now + 86400.0, "set %.0f s after now", p144.setUnix - now);

    return testSummary("astro_emepanel");
}
