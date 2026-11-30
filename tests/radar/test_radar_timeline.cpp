// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Radar timeline model: an emitter heard twice keeps its first time and moves its last time.
#include "radar/radar_timeline.h"
#include "codar/codar_timeline.h"
#include <cstdio>
#include <map>
#include <vector>

using namespace dect2::radar;

static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

int main() {
    RadarTimeline tl;
    tl.hear("3.1 GHz", "S", 10.0, PriClass::Constant);
    tl.hear("3.1 GHz", "S", 25.0);

    const RadarEmitter* e = tl.find("3.1 GHz");
    CHECK(e != nullptr, "emitter heard twice is found");
    if (e) {
        CHECK(e->firstHeard == 10.0, "first heard kept at 10, got %f", e->firstHeard);
        CHECK(e->lastHeard == 25.0, "last heard moved to 25, got %f", e->lastHeard);
        CHECK(e->hits == 2, "two hearings, got %d", e->hits);
        CHECK(e->band == "S", "band kept, got %s", e->band.c_str());
        CHECK(e->pri == PriClass::Constant, "known PRI class kept when a later hearing has none");
    }
    CHECK(tl.size() == 1, "one emitter, got %zu", tl.size());

    tl.hear("9.4 GHz", "X", 30.0);
    CHECK(tl.size() == 2, "second emitter added, got %zu", tl.size());
    CHECK(tl.find("missing") == nullptr, "unknown key not found");

    // feeder: CODAR heard stations, one emitter per radar
    {
        RadarTimeline ft;
        std::map<int, double> fed;
        std::vector<dect2::CdStation> st(2);
        st[0].id = 1; st[0].band = "12 - 14 MHz"; st[0].firstSec = 5.0; st[0].lastSec = 5.0; st[0].periodSec = 0;
        st[1].id = 2; st[1].band = "4.4 - 4.65 MHz"; st[1].firstSec = 8.0; st[1].lastSec = 8.0; st[1].periodSec = 1.0;

        feedCodarStations(ft, fed, st);
        CHECK(ft.size() == 2, "one emitter per radar, got %zu", ft.size());
        const RadarEmitter* r1 = ft.find(codarKey(1));
        const RadarEmitter* r2 = ft.find(codarKey(2));
        CHECK(r1 && r2, "both radars keyed by station id");
        if (r1) {
            CHECK(r1->firstHeard == 5.0 && r1->lastHeard == 5.0, "radar 1 at 5 s, got %f..%f", r1->firstHeard, r1->lastHeard);
            CHECK(r1->hits == 1, "radar 1 heard once, got %d", r1->hits);
            CHECK(r1->pri == PriClass::Unknown, "no repetition measured: PRI unknown");
            CHECK(r1->band == "12 - 14 MHz", "radar 1 band kept, got %s", r1->band.c_str());
        }
        if (r2) CHECK(r2->pri == PriClass::Constant, "measured repetition: PRI constant");

        feedCodarStations(ft, fed, st);   // nothing new since the last call
        CHECK(ft.size() == 2 && ft.find(codarKey(1))->hits == 1 && ft.find(codarKey(2))->hits == 1, "no new sweep, no new hearing");

        st[1].lastSec = 20.0;             // radar 2 swept on until 20 s
        st[0].lastSec = 9.0;              // radar 1 heard again at 9 s
        feedCodarStations(ft, fed, st);
        CHECK(ft.size() == 2, "still one emitter per radar, got %zu", ft.size());
        CHECK(ft.find(codarKey(2))->lastHeard == 20.0 && ft.find(codarKey(2))->firstHeard == 8.0, "radar 2 spans 8..20 s");
        CHECK(ft.find(codarKey(1))->lastHeard == 9.0 && ft.find(codarKey(1))->hits == 2, "radar 1 moved to 9 s, two hearings");
    }

    if (fails == 0) printf("radar_timeline: all checks passed\n");
    return fails == 0 ? 0 : 1;
}
