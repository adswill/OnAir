// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The occupancy heat map: busy share per cell, out-of-range input, day-to-day accumulation, local time of day columns
#include "dect2/occheat/occheat.h"
#include <cstdio>

using dect2::occheat::Heat;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

int main() {
    // empty cells report -1 (no data), not 0
    {
        Heat h(2, 24);
        CHECK(h.rows() == 2 && h.cols() == 24);
        CHECK(h.percent(0, 0) == -1);
        CHECK(h.samples(0, 0) == 0);
    }
    // busy share: 3 of 4 busy is 75
    {
        Heat h(1, 24);
        h.add(0, 9, true); h.add(0, 9, true); h.add(0, 9, true); h.add(0, 9, false);
        CHECK(h.percent(0, 9) == 75.0);
        CHECK(h.samples(0, 9) == 4);
        CHECK(h.percent(0, 10) == -1);   // neighbours untouched
    }
    // out-of-range rows and columns are ignored and read as no data
    {
        Heat h(2, 96);
        h.add(-1, 0, true); h.add(2, 0, true); h.add(0, -1, true); h.add(0, 96, true);
        CHECK(h.samples(0, 0) == 0 && h.samples(1, 95) == 0);
        CHECK(h.percent(5, 5) == -1 && h.samples(0, 96) == 0);
    }
    // degenerate shapes are empty, never fault
    {
        Heat h(0, -3);
        CHECK(h.rows() == 0 && h.cols() == 0);
        CHECK(h.percent(0, 0) == -1);
        h.add(0, 0, true);
        CHECK(h.samples(0, 0) == 0);
    }
    // accumulation over days: the same cell keeps its counts from every day fed in
    {
        Heat day1(1, 24), day2(1, 24);
        for (int i = 0; i < 10; i++) day1.add(0, 20, i < 10);       // day 1: all busy
        for (int i = 0; i < 10; i++) day2.add(0, 20, i < 5);        // day 2: half busy
        day1.merge(day2);
        CHECK(day1.samples(0, 20) == 20);
        CHECK(day1.percent(0, 20) == 75.0);
    }
    // merge of a map of another shape is ignored
    {
        Heat a(1, 24), b(2, 24);
        b.add(1, 3, true);
        a.merge(b);
        CHECK(a.samples(0, 3) == 0);
    }
    // clear empties every cell
    {
        Heat h(1, 24);
        h.add(0, 1, true);
        h.clear();
        CHECK(h.samples(0, 1) == 0 && h.percent(0, 1) == -1);
    }
    // columns: local time of day in equal parts; the UTC offset moves the sample into local hours
    {
        const int64_t midnightUtc = 1700000000 - (1700000000 % 86400);   // a UTC midnight
        CHECK(Heat::columnOf(midnightUtc, 0, 24) == 0);
        CHECK(Heat::columnOf(midnightUtc + 3600 * 13 + 1, 0, 24) == 13);
        CHECK(Heat::columnOf(midnightUtc + 3600 * 13 + 1, 3600 * 2, 24) == 15);   // UTC+2: 15:00 local
        CHECK(Heat::columnOf(midnightUtc + 3600 * 23 + 3599, 0, 24) == 23);
        CHECK(Heat::columnOf(midnightUtc + 3600 * 1, -3600 * 2, 24) == 23);      // UTC-2: 23:00 local, previous day
        CHECK(Heat::columnOf(midnightUtc + 900 * 5 + 10, 0, 96) == 5);          // quarter-hours
        CHECK(Heat::columnOf(midnightUtc, 0, 0) == -1);
    }
    // addAt places the sample by local time of day
    {
        Heat h(1, 24);
        const int64_t t = 1700000000;   // some time of day
        const int col = Heat::columnOf(t, 3600, 24);
        h.addAt(0, t, 3600, true);
        CHECK(h.samples(0, col) == 1 && h.percent(0, col) == 100.0);
        h.addAt(0, t, 3600, false);
        CHECK(h.percent(0, col) == 50.0);
    }
    if (fails) { printf("%d failure(s)\n", fails); return 1; }
    printf("occheat: all checks passed\n");
    return 0;
}
