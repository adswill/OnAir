// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The programme guide window: events that ended more than an hour ago, or start more than 7 days ahead, are pruned per service.
#include "dect2/tv/epg.h"
#include <string>
using namespace dect2;
#include "../common/test_util.h"

static EpgItem ev(int id, int64_t start, const char* title) {
    EpgItem e; e.eventId = id; e.start = start; e.duration = 3600; e.title = title; return e;
}

int main() {
    const int64_t now = 1800000000;
    const ServiceKey k{1, 1, 7};
    {   // default window
        const EpgLimits def;
        CHECK(def.keepPastSec == 3600, "keep past is one hour (%lld)", (long long)def.keepPastSec);
        CHECK(def.maxFutureSec == 7 * 86400, "window ahead is 7 days (%lld)", (long long)def.maxFutureSec);
    }
    {   // prune: the window edges
        EpgDb d;   // ingested with now = 0 so the window does not refuse them here; prune is what is under test
        d.ingest(k, ev(1, now - 3 * 3600, "ended two hours ago"), 0);      // end = now - 2 h: removed
        d.ingest(k, ev(2, now - 90 * 60, "ended in 30 min"), 0);           // end = now + 30 min: kept
        d.ingest(k, ev(3, now + 6 * 86400, "day six"), 0);                 // kept
        d.ingest(k, ev(4, now + 7 * 86400 - 3600, "last hour of window"), 0); // start = now + 7 d - 1 h: kept
        d.ingest(k, ev(5, now + 7 * 86400 + 3600, "past the window"), 0);  // start = now + 7 d + 1 h: removed
        d.ingest(k, ev(6, now + 8 * 86400, "day eight"), 0);              // removed
        const size_t removed = d.prune(now);
        CHECK(removed == 3, "three events outside the window pruned (%zu)", removed);
        const auto left = d.events(k);
        CHECK(left.size() == 3, "three events remain (%zu)", left.size());
        CHECK(left.size() == 3 && left[0].title == "ended in 30 min" && left[1].title == "day six" && left[2].title == "last hour of window",
              "the kept events are the ones inside the window");
        CHECK(d.prune(now) == 0, "a second prune at the same time removes nothing");
    }
    {   // ingest refuses what prune would remove, and a service with nothing left is dropped
        EpgDb d;
        CHECK(!d.ingest(k, ev(7, now - 3 * 3600, "old"), now), "event that ended two hours ago refused");
        CHECK(!d.ingest(k, ev(8, now + 7 * 86400 + 3600, "far"), now), "event starting past 7 days refused");
        CHECK(d.ingest(k, ev(9, now + 7 * 86400 - 3600, "edge"), now), "event starting just inside 7 days accepted");
        EpgDb e;
        e.ingest(k, ev(10, now - 3 * 3600, "gone"), 0);
        CHECK(e.prune(now) == 1 && e.services().empty(), "service with only expired events is removed");
    }
    return testSummary("w4_dvbsched");
}
