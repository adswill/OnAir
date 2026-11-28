// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// HFDL "Remove after": the choices, Never keeps everything, an aircraft goes after its quiet time, each removal is counted once,
// an aircraft heard again comes back, and the choice of Never brings them all back (app/hfdl/hfdl_expire.h).
#include "hfdl/hfdl_expire.h"
#include <cstdio>
static int failures = 0;
#define CHECK(c, ...) do { if (!(c)) { failures++; std::printf("FAIL: " __VA_ARGS__); std::printf("\n"); } } while (0)

int main() {
    using namespace hfdlexpire;
    CHECK(kChoiceCount == 5 && kChoices[0] == 0 && kChoices[1] == 10 && kChoices[4] == 60, "the choices are Never, 10, 20, 30, 60 minutes");
    CHECK(clampMinutes(20) == 20 && clampMinutes(0) == 0 && clampMinutes(15) == 0 && clampMinutes(-5) == 0, "unknown stored values read as Never");

    // Never: nothing is removed, however old
    {
        State st;
        std::vector<Seen> v = {{1, 0.0}};
        CHECK(update(st, v, 100000.0, 0) == 0 && !isHidden(st, 1) && st.removed == 0, "Never keeps every aircraft");
    }

    // 10 minutes: heard at 1000 s; at 1000 + 600 s it is still shown (not more than 10 min quiet), one second later it is removed
    {
        State st;
        std::vector<Seen> v = {{7, 1000.0}, {8, 1500.0}};
        CHECK(update(st, v, 1600.0, 10) == 0 && !isHidden(st, 7), "exactly 10 minutes quiet is still shown");
        CHECK(update(st, v, 1601.0, 10) == 1 && isHidden(st, 7), "one aircraft removed after 10 minutes quiet");
        CHECK(!isHidden(st, 8), "a recently heard aircraft stays");
        CHECK(st.removed == 1, "one removal counted, got %ld", st.removed);
    }

    // the count runs once per removal, not once per frame
    {
        State st;
        std::vector<Seen> v = {{3, 0.0}, {4, 0.0}};
        CHECK(update(st, v, 3600.0, 20) == 2, "two removed together");
        for (int i = 0; i < 50; i++) update(st, v, 3600.0 + i, 20);
        CHECK(st.removed == 2, "the count does not grow while they stay removed, got %ld", st.removed);
    }

    // heard again: it comes back on the map, and a second quiet time is counted again
    {
        State st;
        std::vector<Seen> quiet = {{5, 0.0}};
        update(st, quiet, 1300.0, 10);
        CHECK(isHidden(st, 5) && st.removed == 1, "removed the first time");
        std::vector<Seen> back = {{5, 1300.0}};
        CHECK(update(st, back, 1310.0, 10) == 0 && !isHidden(st, 5), "heard again: back on the map");
        CHECK(st.removed == 1, "coming back is not a removal");
        CHECK(update(st, quiet, 2000.0, 10) == 1 && st.removed == 2, "quiet again: removed and counted again");
    }

    // switching to Never brings every aircraft back and keeps the count
    {
        State st;
        std::vector<Seen> v = {{9, 0.0}};
        update(st, v, 900.0, 10);
        CHECK(isHidden(st, 9), "removed");
        update(st, v, 900.0, 0);
        CHECK(!isHidden(st, 9) && st.removed == 1, "Never brings it back and keeps the count of 1");
    }

    // an aircraft that left the telemetry altogether is no longer hidden
    {
        State st;
        std::vector<Seen> v = {{11, 0.0}};
        update(st, v, 700.0, 10);
        update(st, {}, 700.0, 10);
        CHECK(!isHidden(st, 11), "gone from the telemetry: not hidden any more");
    }

    if (!failures) std::printf("hfdl expire OK\n");
    return failures ? 1 : 0;
}
