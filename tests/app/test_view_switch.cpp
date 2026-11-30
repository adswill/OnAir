// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The top-level view: exactly one of RX, TX, Ham, Scan at a time, RX by default (app/ui/view_switch.h).
#include "../../app/ui/view_switch.h"
#include <cstdio>
#include <initializer_list>

static bool gTx = false, gHam = false, gScan = false;
bool& txViewFlag() { return gTx; }
bool& hamViewFlag() { return gHam; }
bool& scanViewFlag() { return gScan; }

static int failures = 0;
#define CHECK(c, ...) do { if (!(c)) { failures++; std::printf("FAIL: " __VA_ARGS__); std::printf("\n"); } } while (0)

static int shown() { return (int)gTx + (int)gHam + (int)gScan; }

int main() {
    // DefaultIsRx
    CHECK(currentView() == View::Rx && shown() == 0, "default is RX");
    // OneViewAtATime
    for (View a : {View::Rx, View::Tx, View::Ham, View::Scan})
        for (View b : {View::Rx, View::Tx, View::Ham, View::Scan}) {
            setView(a);
            CHECK(currentView() == a && shown() <= 1, "setView %d", (int)a);
            setView(b);
            CHECK(currentView() == b && shown() <= 1, "setView %d then %d", (int)a, (int)b);
        }
    // a flag set by another route (a menu item) is repaired: TX wins, then Ham
    setView(View::Ham); gTx = true;
    CHECK(currentView() == View::Tx && shown() == 1, "menu sets TX over Ham");
    setView(View::Rx); gHam = true; gScan = true;
    CHECK(currentView() == View::Ham && shown() == 1, "Ham over Scan");
    setView(View::Rx);
    CHECK(currentView() == View::Rx, "back to RX");
    if (failures) { std::printf("%d failures\n", failures); return 1; }
    std::printf("view_switch ok\n");
    return 0;
}
