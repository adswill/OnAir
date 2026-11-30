// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The adaptive channel band (dsp/adaptive_chan.h): the numbers at the fixed design, the widening with the offset, the clamps and the redesign rule.
#include "dect2/dsp/adaptive_chan.h"
#include <cstdio>

using namespace dect2;
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: " __VA_ARGS__); printf("\n"); fails++; } } while (0)

static const double kPass = 5400.0, kStop = 9500.0, kHalf = 5100.0;

int main() {
    // before lock: the fixed design, whatever the offset
    ChanBand b = adaptiveChanBand(kPass, kStop, kHalf, 3000.0, false);
    CHECK(b.pass == kPass && b.stop == kStop, "unlocked band %.0f/%.0f, want %.0f/%.0f", b.pass, b.stop, kPass, kStop);

    // locked at zero offset: the same numbers as the fixed design (half width + margin = 5400)
    b = adaptiveChanBand(kPass, kStop, kHalf, 0.0, true);
    CHECK(b.pass == kPass && b.stop == kStop, "locked at 0 Hz band %.0f/%.0f, want %.0f/%.0f", b.pass, b.stop, kPass, kStop);

    // 1.5 kHz off: pass = 5100 + 1500 + 300 = 6900, stop keeps the 4100 Hz transition
    b = adaptiveChanBand(kPass, kStop, kHalf, 1500.0, true);
    CHECK(b.pass == 6900.0 && b.stop == 11000.0, "1.5 kHz band %.0f/%.0f, want 6900/11000", b.pass, b.stop);

    // the sign of the offset does not matter
    ChanBand m = adaptiveChanBand(kPass, kStop, kHalf, -1500.0, true);
    CHECK(m.pass == b.pass && m.stop == b.stop, "-1.5 kHz band %.0f/%.0f differs from +1.5 kHz", m.pass, m.stop);

    // a small offset: 200 Hz gives 5100 + 200 + 300 = 5600
    b = adaptiveChanBand(kPass, kStop, kHalf, 200.0, true);
    CHECK(b.pass == 5600.0, "200 Hz band pass %.0f, want 5600", b.pass);

    // clamps: a very large offset stops at the design plus 2.5 kHz, and a half width far below the design stops at the design less 1 kHz
    b = adaptiveChanBand(kPass, kStop, kHalf, 20000.0, true);
    CHECK(b.pass == kPass + 2500.0 && b.stop == kPass + 2500.0 + 4100.0, "clamped high band %.0f/%.0f", b.pass, b.stop);
    b = adaptiveChanBand(kPass, kStop, 1000.0, 0.0, true);
    CHECK(b.pass == kPass - 1000.0, "clamped low band pass %.0f, want %.0f", b.pass, kPass - 1000.0);

    // redesign only when the offset has moved by more than 300 Hz
    CHECK(!adaptiveChanNeedsRedesign(1500.0, 1500.0 + 300.0), "a 300 Hz move must not redesign");
    CHECK(adaptiveChanNeedsRedesign(1500.0, 1500.0 + 301.0), "a 301 Hz move must redesign");
    CHECK(adaptiveChanNeedsRedesign(1500.0, 1500.0 - 400.0), "a move down must redesign too");

    if (fails) { printf("%d failure(s)\n", fails); return 1; }
    printf("adaptive channel band: all checks passed\n");
    return 0;
}
