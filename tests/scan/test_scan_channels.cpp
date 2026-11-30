// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The Channels tab's listening set: auto open on proven voice, hang close, solo / mute mix (solo wins), span limits, 32 channels, soft CPU limit.
#include "dect2/scan/channel_set.h"
#include <cstdio>

using namespace dect2::scan;

static int gFail = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); gFail++; } } while (0)

static void AutoOpenAndHang() {
    ChannelSet s;
    s.setSpan(145.5e6, 2e6);
    const int id = s.proveVoice(145.5e6, "dmr", 12500, 10.0, -30);
    CHECK(id > 0);
    CHECK(s.find(id)->open);
    CHECK(s.audible(id));
    s.tick(11.4);                                  // inside the 1.5 s hang
    CHECK(s.find(id)->open);
    CHECK(s.hangLeft(*s.find(id), 11.4) > 0.09 && s.hangLeft(*s.find(id), 11.4) < 0.11);
    s.proveVoice(145.5e6, "dmr", 12500, 11.2, -28);   // renewed proof restarts the hang
    s.tick(12.5);
    CHECK(s.find(id)->open);
    s.tick(12.8);                                  // past the 1.5 s hang after the last proof
    CHECK(!s.find(id)->open);
    CHECK(!s.audible(id));
    CHECK(s.find(id)->levelDb == -28);
}

static void SpanAndDuplicates() {
    ChannelSet s;
    s.setSpan(100e6, 1e6);
    CHECK(s.add(101e6, "nfm", 12500) == -1);       // centre + 1 MHz is past the edge
    CHECK(s.add(100.49e6 - 6250, "nfm", 12500) > 0);   // whole width still inside
    CHECK(s.add(100.499e6, "nfm", 12500) == -1);   // half a channel would hang over the edge
    const int a = s.add(99.9e6, "nfm", 12500);
    CHECK(s.add(99.9e6 + 3000, "nfm", 12500) == a);  // within the bandwidth: same channel
    CHECK(s.channels().size() == 2);
    CHECK(s.remove(a));
    CHECK(!s.remove(a));
    CHECK(s.channels().size() == 1);
}

static void SoloMuteMix() {
    ChannelSet s;
    s.setSpan(145.5e6, 2e6);
    const int a = s.proveVoice(145.10e6, "nfm", 12500, 1, -30);
    const int b = s.proveVoice(145.20e6, "nfm", 12500, 1, -30);
    CHECK(s.audible(a) && s.audible(b));
    s.find(a)->muted = true;
    CHECK(!s.audible(a));
    CHECK(s.audible(b));
    s.find(a)->muted = false;
    s.find(b)->solo = true;                        // solo: only the soloed channel plays
    CHECK(!s.audible(a));
    CHECK(s.audible(b));
    s.find(b)->muted = true;                       // solo wins over mute
    CHECK(s.audible(b));
    s.find(a)->solo = true;
    CHECK(s.audible(a) && s.audible(b));
    s.find(b)->solo = false;
    s.find(b)->muted = false;
    s.find(a)->solo = false;
    CHECK(s.audible(a) && s.audible(b));
    s.muteAll(true);
    CHECK(!s.audible(a) && !s.audible(b));
    // a soloed channel that is closed is not audible until it opens
    s.muteAll(false);
    s.find(a)->solo = true;
    s.tick(100);
    CHECK(!s.audible(a));
    CHECK(!s.audible(b));
}

static void ThirtyTwoChannels() {
    ChannelSet s;
    s.setSpan(143.5e6, 10e6);                      // 138.5 .. 148.5 MHz
    for (int i = 0; i < 32; i++) CHECK(s.proveVoice(140.5e6 + i * 100e3, "dmr", 12500, 5.0, -35) > 0);
    CHECK(s.channels().size() == 32);
    CHECK(s.openCount() == 32);
    s.tick(7.0);                                   // all hangs out
    CHECK(s.openCount() == 0);
    int audibleNow = 0;
    for (const ListenChannel& c : s.channels()) audibleNow += s.audible(c.id) ? 1 : 0;
    CHECK(audibleNow == 0);
}

static void SoftLimitFromCpu() {
    ChannelSet s(10.0);                            // 10 ms per frame for all channels
    s.setSpan(145.5e6, 10e6);
    CHECK(s.softLimit() == ChannelSet::kNoLimit);  // no cost measured yet: no limit
    s.reportCost(1.0);
    CHECK(s.softLimit() == 10);
    for (int i = 0; i < 10; i++) CHECK(s.add(144e6 + i * 50e3, "nfm", 12500) > 0);
    CHECK(s.add(146e6, "nfm", 12500) == -1);      // 11th is over the budget
    CHECK(s.channels().size() == 10);
}

int main() {
    AutoOpenAndHang();
    SpanAndDuplicates();
    SoloMuteMix();
    ThirtyTwoChannels();
    SoftLimitFromCpu();
    if (gFail) { printf("%d failed\n", gFail); return 1; }
    printf("scan_channels: all checks passed\n");
    return 0;
}
