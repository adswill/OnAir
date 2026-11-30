// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The heat map's row listing, row slices and text save / load (the activity map's file keeps it across sessions)
#include "dect2/occheat/occheat.h"
#include <cstdio>

using dect2::occheat::Heat;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

int main() {
    // only rows with samples are listed, ascending
    {
        Heat h(5, 24);
        h.add(3, 9, true);
        h.add(1, 0, false);
        const auto r = h.rowsWithData();
        CHECK(r.size() == 2 && r[0] == 1 && r[1] == 3);
    }
    // a slice keeps the cells of the chosen rows in the order given
    {
        Heat h(4, 24);
        h.add(2, 5, true); h.add(2, 5, false);
        const Heat s = h.slice({2, 0});
        CHECK(s.rows() == 2 && s.cols() == 24);
        CHECK(s.percent(0, 5) == 50.0);
        CHECK(s.percent(1, 5) == -1);
    }
    // save then load gives the same shares and sample counts
    {
        Heat h(3, 24);
        h.add(0, 1, true); h.add(0, 1, false); h.add(2, 23, true);
        Heat back(3, 24);
        back.load(h.save());
        CHECK(back.percent(0, 1) == 50.0 && back.samples(0, 1) == 2);
        CHECK(back.percent(2, 23) == 100.0);
        CHECK(back.percent(1, 0) == -1);
    }
    // malformed and out-of-range lines are skipped
    {
        Heat h(2, 24);
        h.load("0 0 1 2\n9 9 1 1\n1 1 5 3\nxx\n");
        CHECK(h.samples(0, 0) == 2);
        CHECK(h.samples(1, 1) == 0);
    }
    if (fails) return 1;
    printf("occheat store: all checks passed\n");
    return 0;
}
