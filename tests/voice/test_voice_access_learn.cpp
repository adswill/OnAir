// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Access code learning (voice/access_learn.h) for the three voice modes that carry a code: DMR colour code (0..15), P25 NAC (0..0xFFF) and
// NXDN RAN (0..63). Each mode: nothing locked at first, locked after three agreeing frames, foreign frames dropped, lock given up after eight.
#include "dect2/voice/access_learn.h"
#include <cstdio>

using dect2::voice::AccessLearner;
#include "../common/test_util.h"

static void testMode(const char* mode, int code, int other, int maxCode) {
    AccessLearner a;
    CHECK(a.locked() < 0, "%s: nothing learned at first", mode);
    CHECK(a.accept(other), "%s: any code is accepted before the lock", mode);
    CHECK(a.observe(code) && a.observe(code), "%s: first two frames used while learning", mode);
    CHECK(a.locked() < 0, "%s: two frames are not enough", mode);
    CHECK(a.observe(code) && a.locked() == code, "%s: locked after three agreeing frames", mode);
    CHECK(!a.accept(other) && !a.observe(other), "%s: a foreign code is dropped once locked", mode);
    CHECK(a.accept(code) && a.observe(code), "%s: the locked code passes", mode);
    CHECK(a.accept(-1), "%s: a frame without a code is never dropped", mode);
    (void)maxCode;
    // a system change: eight foreign frames in a row give the lock up, then the new code is learned
    AccessLearner b;
    for (int i = 0; i < 3; i++) b.observe(code);
    int dropped = 0;
    for (int i = 0; i < AccessLearner::kDropFrames - 1; i++) dropped += b.observe(other) ? 0 : 1;
    CHECK(dropped == AccessLearner::kDropFrames - 1 && b.locked() == code, "%s: still locked after %d foreign frames", mode, dropped);
    CHECK(!b.observe(other) && b.locked() < 0, "%s: lock given up after %d foreign frames in a row", mode, AccessLearner::kDropFrames);
    CHECK(b.observe(other) && b.observe(other) && b.observe(other) && b.locked() == other, "%s: the new code is learned", mode);
    // a single stray frame of another code does not cost the lock
    AccessLearner c;
    for (int i = 0; i < 3; i++) c.observe(code);
    c.observe(other); c.observe(code);
    CHECK(c.locked() == code && c.accept(code), "%s: one stray frame keeps the lock", mode);
}

int main() {
    testMode("DMR colour code", 1, 7, 15);
    testMode("P25 NAC", 0x293, 0x7F4, 0xFFF);
    testMode("NXDN RAN", 5, 12, 63);
    AccessLearner r; for (int i = 0; i < 3; i++) r.observe(9); r.reset();
    CHECK(r.locked() < 0, "reset forgets the learned code");
    return testSummary("voice_access_learn");
}
