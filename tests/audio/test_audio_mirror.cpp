// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// "Also send to": samples written to an AudioOut reach the second device at its volume, and stop when it is off. A fake sink stands in for the
// device; a monitor output is never copied.
#include "dect2/audio/audio_mirror.h"
#include "dect2/audio/audioout.h"
#include <cmath>
#include <cstdio>
#include <vector>

using namespace dect2;
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

struct Got { int calls = 0; int frames = 0; int rate = 0; std::vector<float> v; };

int main() {
    Got got;
    AudioMirror::setSink([&](const float* s, int n, int rate) { got.calls++; got.frames += n; got.rate = rate; got.v.assign(s, s + 2 * n); });
    AudioMirrorConfig c; c.on = true; c.volume = 0.5f;
    AudioMirror::configure(c);
    CHECK(AudioMirror::config() == c, "config is kept");

    AudioOut ao;
    std::vector<float> in(2 * 480, 0.8f);
    const int n = ao.write(in.data(), 480);
    CHECK(n == 480, "write accepted %d frames", n);
    CHECK(got.calls >= 1, "the sink was called");
    CHECK(got.frames == 480, "the sink got %d frames, want 480", got.frames);
    CHECK(got.rate == 48000, "rate %d, want 48000", got.rate);
    CHECK(!got.v.empty() && std::fabs(got.v[0] - 0.4f) < 1e-5f, "volume 0.5 applied: got %f, want 0.4", got.v.empty() ? -1.f : got.v[0]);

    // a monitor output is not copied
    got = Got();
    AudioOut mon; mon.setMonitorRole(true);
    mon.write(in.data(), 480);
    CHECK(got.calls == 0, "a monitor output was copied (%d calls)", got.calls);

    // off: nothing reaches the sink
    c.on = false; AudioMirror::configure(c);
    got = Got();
    ao.write(in.data(), 480);
    CHECK(got.calls == 0, "sink called while off (%d calls)", got.calls);

    // speaker mute only while the copy runs
    c.on = true; c.muteSpeaker = true; AudioMirror::configure(c);
    ao.write(in.data(), 480);
    CHECK(AudioMirror::speakerMuted(), "speaker should be muted while the copy runs");
    c.on = false; AudioMirror::configure(c);
    CHECK(!AudioMirror::speakerMuted(), "speaker must not stay muted when the copy is off");

    AudioMirror::configure(AudioMirrorConfig());
    AudioMirror::setSink(nullptr);
    printf(fails ? "audio_mirror: %d FAILED\n" : "audio_mirror: all passed\n", fails);
    return fails ? 1 : 0;
}
