// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// CODAR / HF ocean radar: range / bearing to lat / lon, distance and bearing back, arrow length by speed (codar_geo.h).
#include "dect2/codar/codar_geo.h"
#include <cmath>
#include <cstdio>
#include <limits>
using namespace dect2::codar::geo;
#include "../common/test_util.h"

int main() {
    const double oneDegKm = kEarthRadiusKm * M_PI / 180.0;
    // east along the equator: one degree of longitude per degree of arc
    LatLon e = destination({0, 0}, 90, oneDegKm);
    CHECK(std::fabs(e.lat) < 1e-9 && std::fabs(e.lon - 1.0) < 1e-9, "east: %.9f %.9f", e.lat, e.lon);
    // north from the equator: one degree of latitude
    LatLon n = destination({0, 0}, 0, oneDegKm);
    CHECK(std::fabs(n.lat - 1.0) < 1e-9 && std::fabs(n.lon) < 1e-9, "north: %.9f %.9f", n.lat, n.lon);
    // zero range stays on the site
    LatLon z = destination({50.5, -4.2}, 123, 0);
    CHECK(std::fabs(z.lat - 50.5) < 1e-12 && std::fabs(z.lon + 4.2) < 1e-12, "zero range moves");
    // across the antimeridian the longitude comes back in [-180, 180)
    LatLon am = destination({0, 179.5}, 90, 100);
    CHECK(am.lon < -179.5 && am.lon >= -180, "antimeridian lon %.6f", am.lon);
    // round trip: destination, then distance and bearing back, for several sites, bearings and ranges
    const LatLon sites[] = {{50.0, -4.0}, {-33.9, 151.2}, {0.0, 0.0}, {64.1, -21.9}};
    const double bears[] = {0, 45, 90, 180, 225, 270, 315, 359.5};
    const double ranges[] = {5, 40, 150, 400};
    int trips = 0;
    for (const LatLon& s : sites)
        for (double b : bears)
            for (double r : ranges) {
                LatLon p = destination(s, b, r);
                double d = distanceKm(s, p);
                double bb = bearingTo(s, p);
                double dbear = std::fabs(bb - b);
                if (dbear > 180) dbear = 360 - dbear;
                CHECK(std::fabs(d - r) < 1e-6, "distance %.9f vs %.1f (bearing %.1f from %.1f %.1f)", d, r, b, s.lat, s.lon);
                CHECK(dbear < 1e-6, "bearing %.9f vs %.1f", bb, b);
                CHECK(p.lon >= -180 && p.lon < 180, "lon range %.6f", p.lon);
                trips++;
            }
    CHECK(trips == 4 * 8 * 4, "trips %d", trips);
    // arrow length: linear with speed, zero when not positive or not a number, clamped at the maximum
    CHECK(arrowKm(0, 0.5, 30) == 0, "zero speed");
    CHECK(arrowKm(-1, 0.5, 30) == 0, "negative speed");
    CHECK(arrowKm(std::numeric_limits<double>::quiet_NaN(), 0.5, 30) == 0, "NaN speed");
    CHECK(arrowKm(10, 0.5, 30) == 5, "linear");
    CHECK(arrowKm(100, 0.5, 30) == 30, "clamped at max");
    CHECK(arrowKm(10, 0, 30) == 0, "no scale");
    // the tip of a vector is `arrowKm` away from the site, along the bearing
    LatLon site{50.0, -4.0};
    LatLon tip = vectorTip(site, 200, 2.0, 1.5, 30);
    CHECK(std::fabs(distanceKm(site, tip) - 3.0) < 1e-6, "tip distance %.9f", distanceKm(site, tip));
    CHECK(std::fabs(bearingTo(site, tip) - 200) < 1e-6, "tip bearing %.9f", bearingTo(site, tip));
    LatLon still = vectorTip(site, 200, 0, 1.5, 30);
    CHECK(std::fabs(still.lat - site.lat) < 1e-12 && std::fabs(still.lon - site.lon) < 1e-12, "zero speed stays on the site");
    return testSummary("codar geo");
}
