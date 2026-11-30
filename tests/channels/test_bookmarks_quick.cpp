// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Bookmarks logic (app/memory/bookmarks_logic.h): quick-store naming, the star toggle, group filtering, scan lock-out.
#include "../../app/memory/bookmarks_logic.h"
#include <cstdio>

static int failures = 0;
#define CHECK(c, ...) do { if (!(c)) { failures++; std::printf("FAIL line %d: ", __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

int main() {
    using namespace bookmarks;
    CHECK(quickName("Noor Dubai", "FM broadcast", "fm", 93900000) == "Noor Dubai", "station wins");
    CHECK(quickName("", "FM broadcast", "fm", 93900000) == "FM broadcast", "band next");
    CHECK(quickName("", "", "AM", 1215000) == "AM 1.215 MHz", "mode and frequency: %s", quickName("", "", "AM", 1215000).c_str());
    CHECK(quickName("", "", "", 7074000) == "7.074 MHz", "no mode: %s", quickName("", "", "", 7074000).c_str());

    dect2::MemoryBank b;
    dect2::Memory m;
    m.freqHz = 93900000; m.mode = "fm"; m.bandwidthHz = 150000; m.name = "stale";
    Toggle t = toggle(b, m, "Noor Dubai", "FM broadcast");
    CHECK(t.added && t.changed && b.size() == 1, "first press stores");
    const dect2::Memory* s = b.find(t.id);
    CHECK(s && s->name == "Noor Dubai" && s->group == kGroup && s->mode == "fm" && s->bandwidthHz == 150000, "stored with name, group, mode, filter");
    CHECK(find(b, 93900000, "fm") != nullptr, "star lit");
    CHECK(find(b, 93900000, "am") == nullptr, "other mode: star off");
    t = toggle(b, m, "Noor Dubai", "FM broadcast");
    CHECK(!t.added && t.changed && b.empty(), "second press removes");
    dect2::Memory z;
    CHECK(!toggle(b, z, "", "").changed && b.empty(), "no frequency: nothing");

    // groups and filtering
    dect2::Memory a1, a2, a3;
    a1.freqHz = 100000000; a1.mode = "fm"; a1.group = "Radio";
    a2.freqHz = 118000000; a2.mode = "am"; a2.group = "Air";
    a3.freqHz = 101000000; a3.mode = "fm"; a3.group = "Radio"; a3.favourite = true;
    b.add(a1); b.add(a2); b.add(a3);
    CHECK(list(b, "").size() == 3, "All");
    const std::vector<size_t> r = list(b, "Radio");
    CHECK(r.size() == 2 && b.all()[r[0]].freqHz == 101000000, "group filter, favourite first");
    CHECK(list(b, "Nope").empty(), "unknown group empty");
    const std::vector<std::string> c = chips(b);
    CHECK(c.size() == 3 && c[0].empty() && c[1] == "Radio" && c[2] == "Air", "chips");
    CHECK(validGroup(b, "Air") == "Air" && validGroup(b, "Gone").empty(), "validGroup");

    // lock out of scan
    const uint64_t id = b.all()[0].id;
    CHECK(setScan(b, id, true) && b.find(id)->scan, "in scan");
    CHECK(setScan(b, id, false) && !b.find(id)->scan, "locked out");
    CHECK(!setScan(b, 9999, true), "unknown id");

    CHECK(memoryTabFirst(b), "memories: tab first");
    dect2::MemoryBank e;
    CHECK(!memoryTabFirst(e), "none: not first");

    if (failures) { std::printf("%d failures\n", failures); return 1; }
    std::printf("bookmarks_quick OK\n");
    return 0;
}
