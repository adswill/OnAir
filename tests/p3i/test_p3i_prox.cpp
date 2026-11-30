// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// PilotAware P3i proximity alert (p3i_prox.h): geometry, the distance and altitude limits, one alert per entry, hysteresis at the edge.
#include "dect2/p3i/p3i_prox.h"
#include <cmath>
#include "../common/test_util.h"
using namespace dect2::p3iprox;

// a point d km from (lat0, lon0) on the given bearing (flat-earth step, fine at these ranges)
static void offset(double lat0, double lon0, double dKm, double brgDeg, double& lat, double& lon) {
    const double r = M_PI / 180, b = brgDeg * r;
    lat = lat0 + dKm * std::cos(b) / 111.32;
    lon = lon0 + dKm * std::sin(b) / (111.32 * std::cos(lat0 * r));
}

int main() {
    const double sLat = 54.70, sLon = 25.30;

    // geometry: 0.1 deg of latitude is about 11.12 km due north; due east at the same latitude is shorter by cos(lat)
    Geo n = geometry(sLat, sLon, 100, sLat + 0.1, sLon, 350);
    CHECK(std::fabs(n.distKm - 11.12) < 0.05, "north distance %.3f km", n.distKm);
    CHECK(std::fabs(n.bearingDeg) < 0.01 || std::fabs(n.bearingDeg - 360) < 0.01, "north bearing %.3f", n.bearingDeg);
    CHECK(std::fabs(n.relAltM - 250) < 1e-9, "relative altitude %.1f m", n.relAltM);
    Geo e = geometry(sLat, sLon, 0, sLat, sLon + 0.1, 0);
    CHECK(std::fabs(e.bearingDeg - 90) < 0.1, "east bearing %.3f", e.bearingDeg);
    CHECK(std::fabs(e.distKm - 0.1 * 111.195 * std::cos(sLat * M_PI / 180)) < 0.05, "east distance %.3f km", e.distKm);
    Geo w = geometry(sLat, sLon, 0, sLat, sLon - 0.1, 0);
    CHECK(std::fabs(w.bearingDeg - 270) < 0.1, "west bearing %.3f", w.bearingDeg);
    Geo same = geometry(sLat, sLon, 0, sLat, sLon, 0);
    CHECK(same.distKm < 1e-9, "same point is zero distance");

    // the default spec is off, 2 km and 300 m
    Spec def;
    CHECK(!def.on && def.radiusKm == 2 && def.bandM == 300, "defaults off / 2 km / 300 m");

    // an aircraft 1.5 km away at 100 m above alerts once on entry
    Spec s; s.on = true;
    const auto at = [&](double dKm, double brg, double altDiff) {
        double la, lo;
        offset(sLat, sLon, dKm, brg, la, lo);
        return geometry(sLat, sLon, 0, la, lo, altDiff);
    };
    Watch wt;
    CHECK(wt.update(0xA1, s, at(1.5, 45, 100)), "enters and alerts");
    CHECK(!wt.update(0xA1, s, at(1.5, 45, 100)), "no second alert while inside");
    CHECK(wt.isInside(0xA1), "inside is kept");

    // outside the distance limit: no alert
    CHECK(!wt.update(0xA2, s, at(2.5, 0, 0)), "beyond 2 km gives no alert");
    // inside the distance but outside the altitude band: no alert
    CHECK(!wt.update(0xA3, s, at(1.0, 180, 400)), "above the 300 m band gives no alert");
    CHECK(!wt.update(0xA3, s, at(1.0, 180, -350)), "below the band gives no alert");

    // hysteresis: leaving takes 15 % more than the limit, so an edge aircraft does not alert again
    Watch hy;
    CHECK(hy.update(0xB1, s, at(1.9, 0, 0)), "edge: enters");
    CHECK(!hy.update(0xB1, s, at(2.1, 0, 0)), "edge: 2.1 km is still inside (2.3 km exit limit)");
    CHECK(!hy.update(0xB1, s, at(2.2, 0, 0)), "edge: still inside, no alert");
    CHECK(!hy.update(0xB1, s, at(2.4, 0, 0)), "edge: leaves beyond 2.3 km");
    CHECK(!hy.isInside(0xB1), "edge: not inside after leaving");
    CHECK(hy.update(0xB1, s, at(1.9, 0, 0)), "edge: alerts again after a real exit and re-entry");

    // off: no alert and no state
    Spec off = s; off.on = false;
    Watch wo;
    CHECK(!wo.update(0xC1, off, at(0.5, 0, 0)), "off gives no alert");
    CHECK(!wo.isInside(0xC1), "off keeps no state");

    // keepOnly drops aircraft that left the table, so a returning one alerts again
    Watch wk;
    CHECK(wk.update(0xD1, s, at(1.0, 0, 0)), "enters");
    wk.keepOnly({0xD9});
    CHECK(!wk.isInside(0xD1), "aircraft not in the table is forgotten");
    CHECK(wk.update(0xD1, s, at(1.0, 0, 0)), "and alerts again when it comes back");

    return fails ? 1 : 0;
}
