// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The KAAL heard-beacon list (core/include/dect2/kaal/kaal_heard.h): rows per station, counts, first and last heard, best SNR,
// duplicate frames and receiver restarts.
#include "dect2/kaal/kaal_heard.h"
#include <cstdio>
#include <cmath>

static int fails = 0;
static void check(bool ok, const char* what) {
    if (!ok) { fails++; std::printf("FAIL: %s\n", what); }
}

static dect2::KaalHeardSample frame(const char* call, uint64_t no, double utc, double snr, const char* grid = "KO26ab") {
    dect2::KaalHeardSample s;
    s.callsign = call; s.grid = grid; s.lat = 54.5; s.lon = 25.3; s.snrDb = snr; s.utc = utc; s.frameNo = no;
    return s;
}

int main() {
    {   // a new station gives one row: count 1, first = last, best SNR = its SNR
        dect2::KaalHeardList l;
        check(l.observe(frame("LY2ABC", 1, 1000.0, 12.0)), "first frame is counted");
        check(l.entries().size() == 1, "one station, one row");
        const dect2::KaalHeard& h = l.entries()[0];
        check(h.callsign == "LY2ABC", "callsign kept");
        check(h.count == 1, "count 1 after one frame");
        check(h.firstUtc == 1000.0 && h.lastUtc == 1000.0, "first and last heard are the frame time");
        check(std::fabs(h.bestSnrDb - 12.0) < 1e-9, "best SNR is the first SNR");
    }
    {   // later frames of the same station: count grows, last heard moves, best SNR is the maximum, first heard stays
        dect2::KaalHeardList l;
        l.observe(frame("LY2ABC", 1, 1000.0, 12.0));
        l.observe(frame("LY2ABC", 2, 1002.0, 9.0));
        l.observe(frame("LY2ABC", 3, 1004.0, 15.5));
        l.observe(frame("LY2ABC", 4, 1006.0, 14.0));
        check(l.entries().size() == 1, "still one row for one station");
        const dect2::KaalHeard& h = l.entries()[0];
        check(h.count == 4, "count 4 after four frames");
        check(h.firstUtc == 1000.0, "first heard unchanged");
        check(h.lastUtc == 1006.0, "last heard is the newest frame");
        check(std::fabs(h.bestSnrDb - 15.5) < 1e-9, "best SNR is the highest seen");
    }
    {   // the same frame polled twice is counted once
        dect2::KaalHeardList l;
        check(l.observe(frame("LY2ABC", 5, 1000.0, 10.0)), "frame 5 counted");
        check(!l.observe(frame("LY2ABC", 5, 1000.0, 10.0)), "frame 5 again is ignored");
        check(l.entries()[0].count == 1, "count stays 1");
    }
    {   // an empty callsign is ignored and leaves no row
        dect2::KaalHeardList l;
        check(!l.observe(frame("", 1, 1000.0, 10.0)), "empty callsign is ignored");
        check(l.entries().empty(), "no row for an empty callsign");
    }
    {   // two stations: one row each, in the order first heard; grid and position follow the latest frame
        dect2::KaalHeardList l;
        l.observe(frame("LY2ABC", 1, 1000.0, 10.0, "KO26ab"));
        l.observe(frame("OH8XYZ", 2, 1001.0, 7.0, "KP20aa"));
        l.observe(frame("LY2ABC", 3, 1002.0, 11.0, "KO26ac"));
        check(l.entries().size() == 2, "two stations, two rows");
        check(l.entries()[0].callsign == "LY2ABC" && l.entries()[1].callsign == "OH8XYZ", "rows in first-heard order");
        check(l.entries()[0].count == 2 && l.entries()[1].count == 1, "counts kept per station");
        check(l.entries()[0].grid == "KO26ac", "grid is the latest one");
    }
    {   // a receiver restart (the frame count starts again at 1) is counted, not blocked
        dect2::KaalHeardList l;
        l.observe(frame("LY2ABC", 7, 1000.0, 10.0));
        check(l.observe(frame("LY2ABC", 1, 2000.0, 10.0)), "frame count going down is counted");
        check(l.entries()[0].count == 2, "count 2 after the restart");
        check(l.entries()[0].lastUtc == 2000.0, "last heard after the restart");
    }
    {   // clear empties the list and forgets the frame count
        dect2::KaalHeardList l;
        l.observe(frame("LY2ABC", 3, 1000.0, 10.0));
        l.clear();
        check(l.entries().empty(), "clear empties the list");
        check(l.observe(frame("LY2ABC", 3, 1000.0, 10.0)), "after clear the same frame number is counted");
    }
    std::printf("%s: %d failure(s)\n", fails ? "FAILED" : "ok", fails);
    return fails ? 1 : 0;
}
