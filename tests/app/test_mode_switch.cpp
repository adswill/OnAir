// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// modeswitch::restartNeeded: retune only, or open the radio again (app/ui/mode_switch.h)
#include "../../app/ui/mode_switch.h"
#include <cstdio>

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

int main() {
    using modeswitch::Input; using modeswitch::restartNeeded;
    Input g;   // General at 2.4 Msps on a radio that retunes live
    g.running = g.liveRetune = g.generalInvolved = true;
    g.curRateHz = 2.4e6; g.newRateHz = 2.4e6; g.newMinRateHz = 0.25e6; g.newCenterHz = 100e6;
    CHECK(!restartNeeded(g));                                   // General to FM at the same rate
    { Input i = g; i.newRateHz = 8e6; i.newMinRateHz = 8e6; CHECK(restartNeeded(i)); }   // General to DVB-T, 8 Msps from 2.4
    { Input i = g; i.liveRetune = false; CHECK(restartNeeded(i)); }                      // a radio that cannot change live
    { Input i = g; i.running = false; CHECK(restartNeeded(i)); }
    { Input i = g; i.generalInvolved = false; CHECK(restartNeeded(i)); }                 // decoder to decoder keeps the old path
    { Input i = g; i.sameRadio = false; CHECK(restartNeeded(i)); }
    { Input i = g; i.newMinRateHz = 3e6; CHECK(restartNeeded(i)); }                      // the decoder needs more than the radio runs at
    { Input i = g; i.newBasebandHz = 1.75e6; CHECK(restartNeeded(i)); }
    { Input i = g; i.radioMinHz = 1e6; i.radioMaxHz = 6e9; i.newCenterHz = 7e9; CHECK(restartNeeded(i)); }
    { Input i = g; i.radioMinHz = 1e6; i.radioMaxHz = 6e9; CHECK(!restartNeeded(i)); }
    printf(fails ? "mode_switch: %d failed\n" : "mode_switch: ok\n", fails);
    return fails != 0;
}
