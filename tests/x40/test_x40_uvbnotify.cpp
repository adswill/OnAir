// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// UVB-76 notifier state machine: buzz stopped after more than 5 s of silence (a gap between buzzes is not a stop), voice started after a
// transmission longer than 4 s, each once; noise alone and a voice with no buzz before it give the right events.
#include "dect2/x40/uvb76_notify.h"
#include <cmath>
#include <cstdio>
#include <vector>
using namespace dect2::x40;
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

// feeds one block of dt seconds per call; records each event with its time
struct Feed {
    Uvb76Notifier n; double t = 0; std::vector<std::pair<Uvb76Event, double>> ev;
    void run(double sec, bool on) { for (double k = 0; k < sec - 1e-9; k += 0.01) { t += 0.01; const Uvb76Event e = n.update(t, on); if (e != Uvb76Event::None) ev.push_back({e, t}); } }
    int count(Uvb76Event e) const { int c = 0; for (auto& p : ev) c += p.first == e; return c; }
};

int main() {
    // a buzz train, 1.2 s buzz and 1.2 s gap, for a minute: no stop, no voice
    { Feed f; for (int i = 0; i < 25; i++) { f.run(1.2, true); f.run(1.2, false); } CHECK(f.ev.empty(), "train: %zu events", f.ev.size()); }
    // the train stops: the stop comes once, after more than 5 s of silence, not before
    {
        Feed f; for (int i = 0; i < 4; i++) { f.run(1.2, true); f.run(1.2, false); } f.run(1.2, true);   // silence is timed from the last buzz
        f.run(4.9, false); CHECK(f.count(Uvb76Event::BuzzStopped) == 0, "stop fired before 5 s");
        f.run(0.5, false); CHECK(f.count(Uvb76Event::BuzzStopped) == 1, "stop count %d after 5.4 s", f.count(Uvb76Event::BuzzStopped));
        f.run(30, false); CHECK(f.count(Uvb76Event::BuzzStopped) == 1, "stop repeated during silence: %d", f.count(Uvb76Event::BuzzStopped));
    }
    // the train comes back and stops again: a second stop
    {
        Feed f; f.run(1.2, true); f.run(6, false); f.run(1.2, true); f.run(1.2, false); f.run(6, false);
        CHECK(f.count(Uvb76Event::BuzzStopped) == 2, "two stops expected, got %d", f.count(Uvb76Event::BuzzStopped));
    }
    // a voice: on for 9 s gives one voice event at about 4 s into it, not at the start, and none more while it goes on
    {
        Feed f; f.run(9, true); f.run(2, false);
        CHECK(f.count(Uvb76Event::VoiceStarted) == 1, "voice count %d", f.count(Uvb76Event::VoiceStarted));
        CHECK(!f.ev.empty() && std::fabs(f.ev[0].second - 4.0) < 0.05, "voice time %.2f", f.ev.empty() ? -1.0 : f.ev[0].second);
        CHECK(f.count(Uvb76Event::BuzzStopped) == 0, "a voice with no buzz before it must not report a buzz stop");
    }
    // a buzz train, then a voice 10 s after the last buzz: the stop, then the voice
    {
        Feed f; for (int i = 0; i < 4; i++) { f.run(1.2, true); f.run(1.2, false); }
        f.run(10, false); f.run(8, true); f.run(1, false);
        CHECK(f.count(Uvb76Event::BuzzStopped) == 1, "stop before voice: %d", f.count(Uvb76Event::BuzzStopped));
        CHECK(f.count(Uvb76Event::VoiceStarted) == 1, "voice after stop: %d", f.count(Uvb76Event::VoiceStarted));
        CHECK(f.ev.size() == 2 && f.ev[0].first == Uvb76Event::BuzzStopped && f.ev[1].first == Uvb76Event::VoiceStarted, "order of events");
    }
    // noise alone (no buzz, no voice) for a minute: nothing
    {
        Feed f; f.run(60, false); CHECK(f.ev.empty(), "silence: %zu events", f.ev.size());
    }
    printf(fails ? "x40 uvbnotify: %d FAILED\n" : "x40 uvbnotify: ok\n", fails);
    return fails ? 1 : 0;
}
