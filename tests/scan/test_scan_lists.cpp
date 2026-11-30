// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Scan lists (Lists tab): tag filter, memories merged with band ranges, lockout rows, the priority clock and the hunt's windows.
#include "dect2/scan/scan_lists.h"
#include <cmath>
#include <cstdio>
#include <limits>

using namespace dect2;
using namespace dect2::scan;

static int gFail = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); gFail++; } } while (0)

static Memory mem(const char* name, uint64_t hz, const char* mode, const char* tags) {
    Memory m; m.name = name; m.freqHz = hz; m.mode = mode; m.tags = tags; return m;
}

static void TagFilter() {
    CHECK(hasTag("air, Local,vhf", "local"));
    CHECK(hasTag("air", "AIR"));
    CHECK(!hasTag("airband", "air"));        // whole word only
    CHECK(!hasTag("", "air"));
    CHECK(!hasTag("air", ""));
    std::vector<Memory> v = {mem("a", 118100000, "am", "air,local"), mem("b", 145500000, "fm", "ham"), mem("c", 0, "fm", "air")};
    CHECK(memoryItems(v, "air").size() == 1);          // the one without a frequency is skipped
    CHECK(memoryItems(v, "").size() == 2);
    CHECK(memoryItems(v, "ham").front().freqHz == 145500000.0);
    const auto tags = memoryTags(v);
    CHECK(tags.size() == 3 && tags[0] == "air" && tags[1] == "ham" && tags[2] == "local");
}

static void MergeAndRanges() {
    std::vector<Memory> v = {mem("a", 118100000, "am", "air"), mem("b", 118100000, "am", "air")};
    std::vector<ListItem> mems = memoryItems(v, "air");
    CHECK(mems.size() == 2);
    ListItem band; band.loHz = 118e6; band.hiHz = 137e6; band.freqHz = 127.5e6; band.mode = "am";
    std::vector<ListItem> merged = mergeLists(mems, {band});
    CHECK(merged.size() == 2);                         // the duplicate point is dropped, the range stays
    CHECK(merged.back().range());
    ListItem other = band; other.mode = "fm"; other.loHz = 1; other.hiHz = 2;
    CHECK(mergeLists({}, {other}).size() == 1);        // ranges are never merged away
}

static void HuntWindows() {
    ListItem p; p.freqHz = p.loHz = p.hiHz = 145.5e6;
    ListItem r; r.loHz = 118e6; r.hiHz = 137e6; r.freqHz = 127.5e6;
    auto w = huntRanges({p, r}, 12.5e3);
    CHECK(w.size() == 2);
    CHECK(std::fabs((w[0].hiHz - w[0].loHz) - 25e3) < 1);   // at least 25 kHz
    CHECK(std::fabs(w[0].loHz - (145.5e6 - 12.5e3)) < 1);
    CHECK(w[1].loHz == 118e6 && w[1].hiHz == 137e6);
    auto wide = huntRanges({p}, 100e3);
    CHECK(std::fabs((wide[0].hiHz - wide[0].loHz) - 100e3) < 1);
}

static void BandRangesByCountry() {
    bandplan::Plan a; a.id = "x"; a.countries = {"DE", "AT"};
    bandplan::Band b1; b1.name = "Airband"; b1.service = "air"; b1.startHz = 118e6; b1.endHz = 137e6; b1.modes = {"AM"};
    bandplan::Band b2; b2.name = "PMR"; b2.service = "pmr"; b2.startHz = 446e6; b2.endHz = 446.2e6;
    a.bands = {b1, b2};
    bandplan::Plan c; c.id = "y"; c.countries = {"GB"};
    c.bands = {b1};
    std::vector<bandplan::Plan> plans = {a, c};
    CHECK(bandRanges(plans, "de").size() == 2);
    CHECK(bandRanges(plans, "DE", "air").size() == 1);
    CHECK(bandRanges(plans, "GB").size() == 1);
    CHECK(bandRanges(plans, "FR").empty());
    CHECK(bandRanges(plans, "DE", "air").front().mode == "AM");
}

static void LockRows() {
    LockoutBook b;
    b.lockPerm(145500000);
    b.lockTimed(433920000, 100.0, 60.0);
    auto rows = lockRows(b, 130.0);
    CHECK(rows.size() == 2);
    CHECK(rows[0].freqHz == 145500000 && rows[0].kind == LockKind::Perm && std::isinf(rows[0].secondsLeft));
    CHECK(rows[1].kind == LockKind::Timed && std::fabs(rows[1].secondsLeft - 30.0) < 1e-9);
    CHECK(lockRows(b, 200.0).size() == 1);             // the timed lock ran out
    b.unlock(145500000);
    CHECK(lockRows(b, 200.0).empty());
}

static void PriorityClockDue() {
    PriorityClock c;
    CHECK(!c.due(1000.0));                             // never configured: never due
    c.configure(5.0, 10.0);
    CHECK(!c.due(14.9));
    CHECK(c.due(15.0));
    c.visited(15.0);
    CHECK(!c.due(19.0));
    CHECK(c.due(20.0));
    c.configure(0.0, 20.0);
    CHECK(!c.due(1e9));                                // 0: never
}

int main() {
    TagFilter();
    MergeAndRanges();
    HuntWindows();
    BandRangesByCountry();
    LockRows();
    PriorityClockDue();
    if (gFail) { printf("%d failure(s)\n", gFail); return 1; }
    printf("scan lists: all checks passed\n");
    return 0;
}
