// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Interrogator group column: Mode S, Mode A/C or both, from the row's own counts.
#include "dect2/uplink/uplink_group.h"
#include <cstdio>
#include <string>

using namespace dect2;
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

int main() {
    UplinkInterrogator s;                       // a Mode S interrogator code, all-calls only
    s.kind = 0; s.allCalls = 5;
    CHECK(uplinkGroup(s) == UplinkGroup::ModeS, "kind 0 with all-calls is Mode S");

    UplinkInterrogator sRoll;                  // a Mode S row heard only as roll-calls
    sRoll.kind = 0; sRoll.rollCalls = 3;
    CHECK(uplinkGroup(sRoll) == UplinkGroup::ModeS, "kind 0 with roll-calls is Mode S");

    UplinkInterrogator ac;                     // Mode A/C interrogations, sidelobe counts do not change the group
    ac.kind = 1; ac.modeA = 4; ac.modeC = 2; ac.sidelobe = 1;
    CHECK(uplinkGroup(ac) == UplinkGroup::ModeAC, "kind 1 is Mode A/C");

    UplinkInterrogator im;                     // intermode all-calls
    im.kind = 2; im.intermode = 7;
    CHECK(uplinkGroup(im) == UplinkGroup::ModeAC, "kind 2 intermode is Mode A/C");

    UplinkInterrogator both;                   // a Mode S row that also carries Mode A/C counts
    both.kind = 0; both.allCalls = 2; both.modeA = 1;
    CHECK(uplinkGroup(both) == UplinkGroup::Both, "Mode S row with Mode A count is Both");

    UplinkInterrogator bothIm;                 // an intermode row that also counted all-calls
    bothIm.kind = 2; bothIm.intermode = 3; bothIm.rollCalls = 1;
    CHECK(uplinkGroup(bothIm) == UplinkGroup::Both, "intermode row with roll-calls is Both");

    CHECK(std::string(uplinkGroupName(UplinkGroup::ModeS)) == "Mode S", "name Mode S");
    CHECK(std::string(uplinkGroupName(UplinkGroup::ModeAC)) == "Mode A/C", "name Mode A/C");
    CHECK(std::string(uplinkGroupName(UplinkGroup::Both)) == "Both", "name Both");

    printf(fails ? "uplink group: %d FAILED\n" : "uplink group: all passed\n", fails);
    return fails ? 1 : 0;
}
