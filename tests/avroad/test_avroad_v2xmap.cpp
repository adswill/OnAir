// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The 802.11p vehicle table: newest sighting per station, and the fade-out after 30 s. Pure logic, no signal needed.
#include "dect2/avroad/avroad_vehicles.h"
#include <cmath>
#include <cstdio>

using namespace dect2::avroad;

static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

static VehicleObs obs(const char* id, double lat, double lon, double t) {
    VehicleObs o; o.id = id; o.kind = "BSM"; o.lat = lat; o.lon = lon; o.timeSec = t; return o;
}

int main() {
    // fade curve: full to 30 s, linear to 0 at 40 s
    CHECK(VehicleTable::fadeAlpha(0) == 1.0, "alpha at 0 s");
    CHECK(VehicleTable::fadeAlpha(30) == 1.0, "alpha at 30 s");
    CHECK(std::fabs(VehicleTable::fadeAlpha(35) - 0.5) < 1e-12, "alpha at 35 s");
    CHECK(VehicleTable::fadeAlpha(40) == 0.0, "alpha at 40 s");
    CHECK(VehicleTable::fadeAlpha(500) == 0.0, "alpha at 500 s");

    // one station: a second sighting replaces the first, an older one does not
    VehicleTable t;
    t.update(obs("00000001", 25.0, 55.0, 10));
    CHECK(t.size() == 1, "one station after one sighting");
    t.update(obs("00000001", 25.1, 55.1, 20));
    CHECK(t.size() == 1, "same station keeps one entry");
    auto v = t.visible(20);
    CHECK(v.size() == 1 && v[0].obs->lat == 25.1 && v[0].obs->timeSec == 20, "newest position kept");
    t.update(obs("00000001", 24.0, 54.0, 15));
    v = t.visible(20);
    CHECK(v.size() == 1 && v[0].obs->lat == 25.1, "older sighting ignored");

    // ageing: station 1 last heard at 20 s, station 2 at 28 s
    t.update(obs("00000002", 26.0, 56.0, 28));
    CHECK(t.visible(45).size() == 2, "both shown at 45 s (ages 25 s and 17 s)");
    v = t.visible(55);
    CHECK(v.size() == 2, "both still shown at 55 s");
    for (const auto& s : v) {
        if (s.obs->id == "00000001") CHECK(std::fabs(s.alpha - 0.5) < 1e-12, "station 1 half faded at 55 s");
        if (s.obs->id == "00000002") CHECK(s.alpha == 1.0, "station 2 full at 55 s");
    }
    v = t.visible(60);
    CHECK(v.size() == 1 && v[0].obs->id == "00000002" && std::fabs(v[0].alpha - 0.8) < 1e-12, "at 60 s only station 2, alpha 0.8");
    CHECK(t.visible(70).empty(), "nothing visible at 70 s");

    // prune drops only what has faded out
    t.prune(55);
    CHECK(t.size() == 2, "prune keeps fading vehicles at 55 s");
    t.prune(60);
    CHECK(t.size() == 1, "prune drops station 1 faded out by 60 s");
    t.prune(70);
    CHECK(t.size() == 0, "prune empties the table");

    // a station heard again comes back at full alpha
    t.update(obs("00000003", 27.0, 57.0, 100));
    t.update(obs("00000003", 27.0, 57.0, 130));
    v = t.visible(130);
    CHECK(v.size() == 1 && v[0].alpha == 1.0, "fresh sighting at full alpha");

    if (fails) { printf("%d failures\n", fails); return 1; }
    printf("avroad_v2xmap: all checks passed\n");
    return 0;
}
