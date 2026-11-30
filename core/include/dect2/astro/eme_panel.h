// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The Moon echo (EME) panel's numbers, pure: the Moon's azimuth and elevation now, its echo Doppler at the tuned frequency, and the next
// moonrise and moonset (epoch seconds, within 24 h). Built on eme.h; the screen formats these values.
#pragma once
#include "dect2/astro/eme.h"

namespace dect2 {
namespace astro {
namespace eme {

struct Panel {
    MoonState moon;               // direction, distance, closing speed and echo Doppler at the tuned frequency
    bool riseOk = false, setOk = false;
    double riseUnix = 0, setUnix = 0;   // next moonrise and moonset, Unix seconds (valid when the flag is set)
};

inline double unixToJd(double unixSec) { return 2440587.5 + unixSec / 86400.0; }
inline double jdToUnix(double jd) { return (jd - 2440587.5) * 86400.0; }

inline Panel panel(const Station& s, double unixSec, double freqHz) {
    const double jd = unixToJd(unixSec);
    Panel p;
    p.moon = moonEcho(s, jd, freqHz);
    const hl::Transit t = moonEvents(s, jd);
    p.riseOk = t.riseJd > 0;
    p.setOk = t.setJd > 0;
    if (p.riseOk) p.riseUnix = jdToUnix(t.riseJd);
    if (p.setOk) p.setUnix = jdToUnix(t.setJd);
    return p;
}

} // namespace eme
} // namespace astro
} // namespace dect2
