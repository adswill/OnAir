// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Radar timeline model: an emitter heard twice keeps its first time and moves its last time.
#include "radar/radar_timeline.h"
#include <cstdio>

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

    if (fails == 0) printf("radar_timeline: all checks passed\n");
    return fails == 0 ? 0 : 1;
}
