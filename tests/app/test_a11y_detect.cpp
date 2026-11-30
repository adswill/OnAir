// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Screen reader support (#667): a running screen reader turns the Settings switch on until the user sets it; after that the switch decides.
#include "dect2/a11y/screen_reader.h"
#include <cstdio>
using dect2::screen_reader::screenReaderOn;
static int failures = 0;
#define CHECK(c, msg) do { if (!(c)) { failures++; std::printf("FAIL: %s\n", msg); } } while (0)

int main() {
    CHECK(screenReaderOn(false, false, true), "not set by the user, screen reader running: on");
    CHECK(!screenReaderOn(false, false, false), "not set by the user, no screen reader: off");
    CHECK(!screenReaderOn(true, false, true), "user switched it off: off even with a screen reader running");
    CHECK(screenReaderOn(true, true, false), "user switched it on: on without a screen reader");
    if (failures == 0) std::printf("PASS a11y_detect\n");
    return failures == 0 ? 0 : 1;
}
