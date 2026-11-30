// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// FLARM proximity alert (flarm_zone.h): geometry, the distance and altitude limits, one alert per entry, hysteresis at the edge.
#include "dect2/flarm/flarm_zone.h"
#include <cmath>
#include "../common/test_util.h"
using namespace dect2;

// a point d km from (lat0, lon0) on the given bearing (flat-earth step, fine at these ranges)
static void offset(double lat0, double lon0, double dKm, double brgDeg, double& lat, double& lon) {
    const double r = M_PI / 180, b = brgDeg * r;
    lat = lat0 + dKm * std::cos(b) / 111.32;
    lon = lon0 + dKm * std::sin(b) / (111.32 * std::cos(lat0 * r));
}

int main() {
    const double sLat = 54.70, sLon = 25.30;

    // geometry: 0.1 deg of latitude is about 11.12 km due north; due east at the same latitude is shorter by cos(lat)
    ZoneGeo n = zoneGeometry(sLat, sLon, 100, sLat + 0.1, sLon, 350);
    CHECK(std::fabs(n.distKm - 11.12) < 0.05, "north distance %.3f km", n.distKm);
    CHECK(std::fabs(n.bearingDeg) < 0.01 || std::fabs(n.bearingDeg - 360) < 0.01, "north bearing %.3f", n.bearingDeg);
    CHECK(std::fabs(n.relAltM - 250) < 1e-9, "relative altitude %.1f m", n.relAltM);
    ZoneGeo e = zoneGeometry(sLat, sLon, 0, sLat, sLon + 0.1, 0);
    CHECK(std::fabs(e.bearingDeg - 90) < 0.1, "east bearing %.3f", e.bearingDeg);   // a great circle bends poleward: 89.96 at 54.7 N
    CHECK(std::fabs(e.distKm - 0.1 * 111.195 * std::cos(sLat * M_PI / 180)) < 0.05, "east distance %.3f km", e.distKm);
    ZoneGeo w = zoneGeometry(sLat, sLon, 0, sLat, sLon - 0.1, 0);
    CHECK(std::fabs(w.bearingDeg - 270) < 0.1, "west bearing %.3f", w.bearingDeg);
    ZoneGeo same = zoneGeometry(sLat, sLon, 0, sLat, sLon, 0);
    CHECK(same.distKm < 1e-9, "same point distance %.12f", same.distKm);

    ZoneSpec z; z.on = true; z.radiusKm = 5; z.bandM = 300;
    auto at = [&](double dKm, double brg, double alt) {
        double la, lo; offset(sLat, sLon, dKm, brg, la, lo);
        return zoneGeometry(sLat, sLon, 0, la, lo, alt);
    };

    // limits: inside both, outside either
    CHECK(ZoneWatch::inside(z, at(4, 30, 100), 1.0), "4 km, +100 m is inside");
    CHECK(ZoneWatch::inside(z, at(4, 30, -300), 1.0), "the band edge itself (-300 m) is inside");
    CHECK(!ZoneWatch::inside(z, at(6, 30, 100), 1.0), "6 km is outside");
    CHECK(!ZoneWatch::inside(z, at(4, 30, 400), 1.0), "+400 m is outside the band");
    CHECK(!ZoneWatch::inside(z, at(4, 30, -301), 1.0), "-301 m is outside the band");

    // one alert per entry: enter once, stay quiet while inside
    ZoneWatch wa;
    int alerts = 0;
    alerts += wa.update(0xA1, z, at(8, 0, 0)) ? 1 : 0;
    CHECK(alerts == 0, "outside gives no alert");
    alerts += wa.update(0xA1, z, at(4, 0, 0)) ? 1 : 0;
    CHECK(alerts == 1 && wa.isInside(0xA1), "entering gives one alert");
    for (int i = 0; i < 10; i++) alerts += wa.update(0xA1, z, at(4 + 0.1 * i, 0, 0)) ? 1 : 0;
    CHECK(alerts == 1, "staying inside gives no more alerts (got %d)", alerts);

    // hysteresis: an aircraft at the edge that flaps between 5.0 and 5.6 km alerts once; past 5.75 km (1.15 x 5) it has left
    ZoneWatch wb;
    int flap = 0;
    flap += wb.update(0xB2, z, at(4.9, 0, 0)) ? 1 : 0;      // enters
    for (int i = 0; i < 10; i++) {
        flap += wb.update(0xB2, z, at(5.1, 0, 0)) ? 1 : 0;
        flap += wb.update(0xB2, z, at(5.6, 0, 0)) ? 1 : 0;
    }
    CHECK(flap == 1 && wb.isInside(0xB2), "edge flapping inside the hysteresis gives one alert (got %d)", flap);
    wb.update(0xB2, z, at(5.9, 0, 0));                        // beyond 5.75 km: has left
    CHECK(!wb.isInside(0xB2), "beyond the exit limit the aircraft has left");
    CHECK(wb.update(0xB2, z, at(4.5, 0, 0)), "coming back after leaving alerts again");

    // altitude hysteresis: leaving needs more than 345 m (1.15 x 300)
    ZoneWatch wc;
    CHECK(wc.update(0xC3, z, at(1, 0, 0)), "enters at 0 m");
    wc.update(0xC3, z, at(1, 0, 330));
    CHECK(wc.isInside(0xC3), "330 m is still inside the band with hysteresis");
    wc.update(0xC3, z, at(1, 0, 360));
    CHECK(!wc.isInside(0xC3), "360 m has left the band");

    // the zone is off by default: no alert and no state
    ZoneSpec off; ZoneWatch wd;
    CHECK(!wd.update(0xD4, off, at(1, 0, 0)), "off gives no alert");
    CHECK(!wd.isInside(0xD4), "off keeps no state");

    // keepOnly drops aircraft that left the table, so a returning one alerts again
    ZoneWatch we;
    CHECK(we.update(0xE5, z, at(2, 0, 0)), "enters");
    we.keepOnly({0xF6});
    CHECK(!we.isInside(0xE5), "aircraft not in the table is forgotten");
    CHECK(we.update(0xE5, z, at(2, 0, 0)), "and alerts again when it comes back");

    return fails ? 1 : 0;
}
