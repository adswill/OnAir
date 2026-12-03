// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors
#include "dect2/fastscan/hunt_ui.h"
#include <cstdio>
using namespace dect2::fastscan;
static int gFail = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); gFail++; } } while (0)
int main() {
    FreqRange r;
    CHECK(huntRangeText("120-150", r) && r.loHz == 120e6 && r.hiHz == 150e6);
    CHECK(huntRangeText("121.5", r) && r.loHz < 121.5e6 && r.hiHz > 121.5e6);
    CHECK(!huntRangeText("150-120", r));
    CHECK(!huntRangeText("abc", r));
    CHECK(huntRangeFromView(100e6, 110e6, r) && r.hiHz == 110e6);
    CHECK(!huntRangeFromView(110e6, 100e6, r));
    for (const auto& c : huntChoices()) CHECK(huntTarget(c.id) != nullptr);
    bool hasTetra = false;
    for (const auto& c : huntChoices()) if (std::string(c.id) == "tetra") hasTetra = true;
    CHECK(hasTetra);
    const HuntTarget* t = huntTarget("dmr");
    FreqRange fr{440e6, 450e6};
    const std::string l = huntLine(huntSetup(fr, *t, 0, radioProfile("rtlsdr")));
    CHECK(l.find("step") == 0 && l.find("dwell") != std::string::npos && l.find("confirm") != std::string::npos);
    printf("%s\n", l.c_str());
    FoundList fl;
    fl.seen("am", 131.725e6, 1.0); fl.seen("am", 131.7251e6, 3.0, 2); fl.seen("dmr", 131.725e6, 4.0);
    CHECK(fl.all().size() == 2 && fl.all()[0].lastSeenSec == 3.0 && fl.all()[0].frames == 2);
    CHECK(huntTarget("am")->voice && !huntTarget("dmr")->voice);
    printf(gFail ? "hunt_ui: %d FAILED\n" : "hunt_ui: all passed\n", gFail);
    return gFail ? 1 : 0;
}
