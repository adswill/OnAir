// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Two radios in the hunt: the sweep radio is the main receiver (park, as with one radio), or it is another radio (the main receiver takes
// the hit, and while it holds one, the catches are only logged).
#include "dect2/scan/two_radio.h"
#include <cstdio>

using namespace dect2::scan;

static int gFail = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); gFail++; } } while (0)

int main() {
    // one radio: the sweeping radio is the main one, it parks whether or not a hit is held
    CHECK(twoRadioAct(true, false) == TwoRadioAct::Park);
    CHECK(twoRadioAct(true, true) == TwoRadioAct::Park);
    // two radios: the main receiver takes a hit while it is free
    CHECK(twoRadioAct(false, false) == TwoRadioAct::TuneMain);
    // two radios: a catch while the main receiver holds a hit is logged only
    CHECK(twoRadioAct(false, true) == TwoRadioAct::LogOnly);

    if (gFail == 0) std::printf("scan_two_radio: all checks passed\n");
    return gFail == 0 ? 0 : 1;
}
