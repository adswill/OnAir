// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// kit::advancedSection: a closed-by-default section that a click flips (app/ui/kit/advanced_logic.h).
#include "../../app/ui/kit/advanced_logic.h"
#include <cstdio>

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

int main() {
    using kit::advanced::toggled;

    bool open = false;                    // closed by default
    CHECK(!open);
    open = toggled(open);
    CHECK(open);                          // one click opens it
    open = toggled(open);
    CHECK(!open);                         // a second click closes it again
    CHECK(toggled(toggled(false)) == false);

    std::printf(fails ? "test_kit_advanced: %d FAIL\n" : "test_kit_advanced: OK\n", fails);
    return fails ? 1 : 0;
}
