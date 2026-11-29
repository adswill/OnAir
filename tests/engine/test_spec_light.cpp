// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors
// The spectrum light mode (#734): wide rates cap, a fast machine stays full, a slow one steps down, recovery has hysteresis.
#include "dect2/engine/spec_light.h"
#include "dect2/dsp/spectrum.h"
#include <cstdio>
using namespace dect2;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)
int main() {
    using namespace speclight;
    // wide rates: 32k bins, one block; narrow rates untouched
    CHECK(capBins(65536, 10e6) == 32768); CHECK(capBins(65536, 2.4e6) == 65536);
    CHECK(blocksFor(10e6, 2) == 1); CHECK(blocksFor(2.4e6, 2) == 2);
    CHECK(binsAtStep(65536, 10e6, 0) == 32768); CHECK(binsAtStep(65536, 2.4e6, 0) == 65536);
    CHECK(binsAtStep(65536, 10e6, 3) == 8192); CHECK(binsAtStep(8192, 1e6, 3) == 8192);
    CHECK(SpectrumAnalyzer::autoSize(10e6) == 32768);   // the analyser itself caps too
    // fast machine: 25% load for a minute stays at step 0
    State f; for (int i = 0; i < 60; i++) update(f, 0.25); CHECK(f.step == 0);
    // slow machine: 90% load steps down each second, to the floor
    State s; CHECK(update(s, 0.9) == 1); CHECK(update(s, 0.8) == 2); CHECK(update(s, 0.8) == 3); CHECK(update(s, 0.9) == 3);
    // in between (30..60%) holds
    for (int i = 0; i < 20; i++) update(s, 0.45); CHECK(s.step == 3);
    // recovery only after kCalmSeconds calm seconds in a row; a busy-ish blip resets the count
    for (int i = 0; i < kCalmSeconds - 1; i++) update(s, 0.1); CHECK(s.step == 3);
    update(s, 0.45); for (int i = 0; i < kCalmSeconds - 1; i++) update(s, 0.1); CHECK(s.step == 3);
    update(s, 0.1); CHECK(s.step == 2);
    for (int i = 0; i < 3 * kCalmSeconds; i++) update(s, 0.1); CHECK(s.step == 0);
    printf(fails ? "spec_light: FAILED\n" : "spec_light: ok\n");
    return fails ? 1 : 0;
}
