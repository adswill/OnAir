// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/railway/railway_trend.h"
#include "../common/test_util.h"
using namespace dect2;

static railway::Message reading(const char* locomotive, int kpa, double t, const char* train = "") {
    railway::Message m;
    m.locomotive = locomotive; m.train = train; m.pressureKpa = kpa; m.timeSec = t;
    return m;
}

int main() {
    // the ring keeps insertion order and reads back oldest first
    {
        PressureRing r;
        CHECK(r.size() == 0, "empty ring");
        r.push(1.0, 480); r.push(2.0, 470); r.push(3.0, 462);
        CHECK(r.size() == 3 && r.at(0).kpa == 480 && r.at(2).kpa == 462 && r.at(1).timeSec == 2.0, "insertion order");
    }
    // past capacity the oldest readings fall out and the count stops at kCapacity
    {
        PressureRing r;
        for (int i = 0; i < (int)PressureRing::kCapacity + 5; i++) r.push(i, 400 + i);
        CHECK(r.size() == PressureRing::kCapacity, "size capped at %zu", PressureRing::kCapacity);
        CHECK(r.at(0).kpa == 405 && r.at(0).timeSec == 5.0, "oldest kept is the 6th push");
        CHECK(r.at(PressureRing::kCapacity - 1).kpa == 400 + (int)PressureRing::kCapacity + 4, "newest is the last push");
    }
    // rebuild: newest-first input, readings without pressure skipped, trains kept apart
    {
        std::vector<railway::Message> hist = {
            reading("HXD3C-0375", 462, 30.0),
            reading("HXD3C-0375", -1, 25.0),          // no pressure in this frame
            reading("HXD3C-0375", 470, 20.0),
            reading("HXD1-0011", 500, 10.0),
            reading("", 300, 5.0),                    // no key at all: dropped
        };
        PressureTrends t;
        t.rebuild(hist);
        CHECK(t.trains() == 2, "two trains, got %zu", t.trains());
        const auto* a = t.find(hist[0]);
        CHECK(a && a->size() == 2 && a->at(0).kpa == 470 && a->at(1).kpa == 462, "oldest first, pressure-less frame skipped");
        CHECK(a && a->at(0).timeSec == 20.0 && a->at(1).timeSec == 30.0, "times kept");
        const auto* b = t.find(hist[3]);
        CHECK(b && b->size() == 1 && b->at(0).kpa == 500, "second train separate");
        CHECK(t.find(reading("NOPE", 1, 0)) == nullptr, "unknown train has no trend");
    }
    // a train number is preferred over the locomotive as the key
    {
        railway::Message m = reading("HXD3C-0375", 450, 1.0, "D1234");
        CHECK(PressureTrends::key(m) == "D1234", "train number key");
        CHECK(PressureTrends::key(reading("HXD3C-0375", 450, 1.0)) == "HXD3C-0375", "locomotive key fallback");
    }
    // rebuild replaces the previous history, and the train count is bounded
    {
        PressureTrends t;
        t.rebuild({reading("A-1", 450, 1.0)});
        t.rebuild({reading("B-2", 460, 2.0)});
        CHECK(t.trains() == 1 && t.find(reading("A-1", 0, 0)) == nullptr, "rebuild replaces history");
        std::vector<railway::Message> many;
        for (int i = 0; i < (int)PressureTrends::kMaxTrains + 10; i++) many.push_back(reading(("L-" + std::to_string(i)).c_str(), 400, (double)i));
        t.rebuild(many);
        CHECK(t.trains() == PressureTrends::kMaxTrains, "train count capped at %zu, got %zu", PressureTrends::kMaxTrains, t.trains());
    }
    return testSummary("test_klwtrend");
}
