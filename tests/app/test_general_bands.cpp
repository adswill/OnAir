// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The General band buttons, the last frequency per band and the tuning key map (app/general/general_bands.h).
#include "../../app/general/general_bands.h"

#include <cstdio>
#include <string>

namespace {
int fails = 0;
void check(bool ok, const char* what) {
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", what); fails++; }
}
}  // namespace

int main() {
    using namespace genbands;

    size_t n = 0;
    const BandSpec* b = bandList(n);
    check(n == 24, "24 band buttons (LW, MW, 15 SW 120 m to 10 m, FM, Air, Marine, CB, PMR, 2 m, 70 cm)");
    check(b[0].loHz < b[1].loHz, "LW comes before MW");
    for (size_t i = 0; i < n; i++) check(b[i].hiHz > b[i].loHz, "every band has a range");

    const BandSpec* two = findBand("2 m");
    check(two && two->loHz == 144e6 && two->hiHz == 148e6 && std::string(two->service) == "ham", "2 m is the ham range 144-148 MHz");
    check(findBand("Nope") == nullptr, "an unknown band name is not found");

    BandMemory m;
    check(!m.has("FM"), "nothing remembered at first");
    check(m.get("FM", 88.5e6) == 88.5e6, "no memory: the fallback (band start)");
    m.note("FM", 101.1e6);
    m.note("FM", 102.3e6);
    check(m.get("FM", 88.5e6) == 102.3e6, "the newest frequency in the band is kept");
    check(m.get("MW", 0.6e6) == 0.6e6, "another band is not affected");

    check(keyAction(kPageUp) == KeyAct::BandPrev, "PageUp is band previous");
    check(keyAction(kPageDown) == KeyAct::BandNext, "PageDown is band next");
    check(keyAction('[') == KeyAct::MemPrev, "[ is previous memory");
    check(keyAction(']') == KeyAct::MemNext, "] is next memory");
    check(keyAction('/') == KeyAct::Scan, "/ starts and stops the scan");
    check(keyAction('L') == KeyAct::Lockout, "L locks out");
    check(keyAction('B') == KeyAct::Bookmark, "B bookmarks");
    check(keyAction('R') == KeyAct::Record, "R records");
    const int kept[] = {'1', '9', ' ', 'M', 'F', 'I', 'C'};
    for (int k : kept) check(keyAction(k) == KeyAct::None, "existing keys keep their meaning (no new action)");

    if (fails == 0) std::printf("general_bands: all checks passed\n");
    return fails == 0 ? 0 : 1;
}
