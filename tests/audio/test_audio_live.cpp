// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// #736: a LIVE sound card (a rig's USB codec behind Hamlib) at 48 kHz, real audio on the left channel, through the whole engine: the mode
// wants 288 kHz, so the source interpolates up. The live path differs from a WAV standing in for the card (no pacing, the ring drops when the
// receiver is slow), so the card here is the platform's push input (audio_push.h), fed in real time by a thread. The spectrum, and not only
// the gain meter, must show the tone within a few seconds, also when the card delivers silence first (the codec is not up yet) and when the
// tone is on the left channel only with a DC offset. Never opens a real device.
#include "dect2/engine/engine.h"
#include "dect2/engine/engine_testkit.h"
#include "dect2/engine/mode_tuning.h"
#include "dect2/source/audio_if.h"
#include "dect2/source/audio_push.h"
#include "dect2/common/mathconst.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <thread>
#include <vector>
using namespace dect2;
#include "../common/test_util.h"

using Clock = std::chrono::steady_clock;

// a card that delivers `silentMs` of exact zeros, then a tone on the left channel (right silent), in real time in 10 ms pieces
static void feed(std::atomic<bool>& run, int silentMs, double toneHz, float amp, float dc) {
    std::vector<float> st(480 * 2);
    uint64_t n = 0;
    const auto t0 = Clock::now();
    int piece = 0;
    while (run) {
        const bool silent = piece * 10 < silentMs;
        for (int i = 0; i < 480; i++, n++) {
            st[2 * i] = silent ? 0.f : amp * (float)std::sin(2 * dect2::math::kPi * toneHz * (double)n / 48000.0) + dc;
            st[2 * i + 1] = 0.f;
        }
        audioPushWrite(st.data(), 480);
        piece++;
        std::this_thread::sleep_until(t0 + std::chrono::milliseconds(10 * piece));
    }
}

// returns the seconds from start until the spectrum showed the tone (peak bin near toneHz and well above the floor), or -1
static double runCase(const char* name, int silentMs, int chan, float dc) {
    audioPushConfigure(48000, 2.0);
    audioPushReset();
    std::atomic<bool> run{true};
    const double toneHz = 1500;
    std::thread th(feed, std::ref(run), silentMs, toneHz, 0.1f, dc);
    Engine e;
    DeviceInfo dev;
    dev.kind = DeviceInfo::Audio;
    dev.serial = "push";
    dev.name = "Sound card: live";
    TuneSettings t;
    const int stdMode = 27;   // FT8
    const ModeTuning* mt = modeTuning(stdMode);
    t.centerHz = 14.074e6;
    t.bandwidthMhz = mt ? mt->bandwidthMhz : 0.003;
    t.sampleRate = mt ? mt->sampleRate : 48000;
    t.radio["audio_iq"] = "3";   // real (mono)
    t.radio["audio_chan"] = std::to_string(chan);
    t.radio["audio_if_hz"] = "0";
    t.radio["audio_dc"] = "1";
    t.radio["audio_rate"] = "48000";
    e.setStandard(stdMode);
    AudioIfConfig cfg = audioIfConfigOf(t);
    const double view = audioAfViewOffsetHz(cfg);
    e.setSpectrumShiftHz(-view);   // "Audio range"
    FileOptions fo;
    double found = -1;
    if (!e.start(dev, t, fo)) { CHECK(false, "%s: engine start", name); run = false; th.join(); return -1; }
    const double sr = e.sampleRate();
    CHECK(sr >= 250000, "%s: the receivers run at %g for a card at 48000", name, sr);
    const auto t0 = Clock::now();
    SpectrumFrame sf;
    uint64_t seq = 0;
    double lastRms = -999, lastPk = -999;
    while (Clock::now() - t0 < std::chrono::seconds(12) && found < 0) {
        if (e.latestSpectrum(sf, seq)) {
            seq = sf.seq;
            const int n = (int)sf.dbfs.size();
            int pk = 0;
            for (int i = 0; i < n; i++) if (sf.dbfs[(size_t)i] > sf.dbfs[(size_t)pk]) pk = i;
            const double hz = (pk - n / 2) * (sr / n) + view;
            lastRms = sf.stats.rmsDbfs; lastPk = sf.dbfs[(size_t)pk];
            if (sf.dbfs[(size_t)pk] > -80 && sf.stats.rmsDbfs > -60 && std::fabs(hz - toneHz) < 150) found = std::chrono::duration<double>(Clock::now() - t0).count();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    printf("%-22s rate %.0f: tone on the spectrum after %.1f s (last rms %.1f dBFS, peak bin %.1f dB)\n", name, sr, found, lastRms, lastPk);
    e.stop();
    run = false;
    th.join();
    return found;
}

int main() {
    const double a = runCase("live_left", 0, 0, 0.f);
    CHECK(a >= 0 && a < 4, "a live card's tone is not on the spectrum within 4 s (%.1f)", a);
    const double b = runCase("live_left_dc", 0, 0, 0.05f);
    CHECK(b >= 0 && b < 4, "with a DC offset: not on the spectrum within 4 s (%.1f)", b);
    const double c = runCase("live_late_start", 3000, 0, 0.f);   // zeros for 3 s, then the codec comes up
    CHECK(c >= 0 && c < 8, "a card that starts after 3 s of zeros: tone not on the spectrum within 8 s (%.1f)", c);
    const double d = runCase("live_mix", 0, 2, 0.f);
    CHECK(d >= 0 && d < 4, "channel mix: not on the spectrum within 4 s (%.1f)", d);
    return testSummary("audio live");
}
