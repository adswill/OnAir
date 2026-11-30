// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The General receiver's A and B frequency slots: store, recall and swap (app/general/general_vfoab.h).
#include "../../app/general/general_vfoab.h"

#include <cstdio>

namespace {
int fails = 0;
void check(bool ok, const char* what) {
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", what); fails++; }
}
}  // namespace

int main() {
    using namespace genvfoab;

    VfoAB v;
    check(v.recall(Slot::A) == -1.0, "an empty A slot recalls -1");
    check(v.recall(Slot::B) == -1.0, "an empty B slot recalls -1");

    v.store(Slot::A, 145.5);
    v.store(Slot::B, 439.9);
    check(v.recall(Slot::A) == 145.5, "A keeps the stored frequency");
    check(v.recall(Slot::B) == 439.9, "B keeps the stored frequency");

    v.store(Slot::A, 144.3);
    check(v.recall(Slot::A) == 144.3, "storing A again replaces it");
    check(v.recall(Slot::B) == 439.9, "storing A does not touch B");

    v.swap();
    check(v.recall(Slot::A) == 439.9, "after swap A holds the old B");
    check(v.recall(Slot::B) == 144.3, "after swap B holds the old A");

    v.swap();
    check(v.recall(Slot::A) == 144.3 && v.recall(Slot::B) == 439.9, "a second swap restores both");

    VfoAB e;
    e.store(Slot::A, 7.1);
    e.swap();
    check(e.recall(Slot::A) == -1.0, "swapping into an empty B leaves A empty");
    check(e.recall(Slot::B) == 7.1, "swapping moves A into B");

    e.store(Slot::B, 0.0);
    check(e.recall(Slot::B) == -1.0, "storing 0 empties the slot");

    if (fails) { std::fprintf(stderr, "%d failure(s)\n", fails); return 1; }
    std::puts("general_vfoab: all checks passed");
    return 0;
}
