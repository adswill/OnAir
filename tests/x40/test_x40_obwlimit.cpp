// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Occupied bandwidth meter limit: PASS / FAIL of the measured 99 % bandwidth against the user limit, with the tolerance. Pure logic.
#include "dect2/x40/obw_limit.h"
#include <cstdio>

using dect2::x40::ObwVerdict;
using dect2::x40::obwLimitVerdict;

static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

int main() {
    // no verdict without a measurement or without a limit
    CHECK(obwLimitVerdict(-1, 25000) == ObwVerdict::None, "no measurement");
    CHECK(obwLimitVerdict(0, 25000) == ObwVerdict::None, "zero measurement");
    CHECK(obwLimitVerdict(20000, 0) == ObwVerdict::None, "no limit (0)");
    CHECK(obwLimitVerdict(20000, -5) == ObwVerdict::None, "negative limit");

    // inside and outside the limit
    CHECK(obwLimitVerdict(20000, 25000) == ObwVerdict::Pass, "well under the limit");
    CHECK(obwLimitVerdict(25000, 25000) == ObwVerdict::Pass, "exactly at the limit");
    CHECK(obwLimitVerdict(25500, 25000) == ObwVerdict::Fail, "2 %% over the limit");

    // the tolerance: 0.5 % of the limit passes, beyond it fails
    CHECK(obwLimitVerdict(25100, 25000) == ObwVerdict::Pass, "0.4 %% over, inside the tolerance");
    CHECK(obwLimitVerdict(25120, 25000) == ObwVerdict::Pass, "0.48 %% over, just inside the tolerance");
    CHECK(obwLimitVerdict(25150, 25000) == ObwVerdict::Fail, "0.6 %% over, beyond the tolerance");
    CHECK(obwLimitVerdict(25100, 25000, 0.0) == ObwVerdict::Fail, "a zero tolerance fails 0.4 %% over");
    CHECK(obwLimitVerdict(26000, 25000, 0.05) == ObwVerdict::Pass, "a 5 %% tolerance passes 4 %% over");

    printf(fails ? "x40 obwlimit: %d FAILED\n" : "x40 obwlimit: ok\n", fails);
    return fails ? 1 : 0;
}
