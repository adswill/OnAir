// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/audio/audio_mirror.h"
#include "dect2/audio/audioout.h"
#include <atomic>
#include <mutex>
#include <vector>

namespace dect2 {
namespace {
std::mutex gMx;                       // everything below except the atomics
AudioMirrorConfig gCfg;
std::unique_ptr<AudioOut> gOut;       // the second device, open while on
int gOpenRate = 0;                    // rate gOut was started at
bool gFailed = false;                 // the device did not open for this configuration: no retry until it changes
std::string gErr;
std::function<void(const float*, int, int)> gSink;
std::vector<float> gBuf;
std::atomic<bool> gOn{false};
std::atomic<bool> gMuteSpk{false};

void closeOut() {
    if (gOut) gOut->stop();
    gOut.reset();
    gOpenRate = 0;
    gFailed = false;
}

void updateMute() { gMuteSpk = gCfg.on && gCfg.muteSpeaker && (gSink || gOut); }
}  // namespace

void AudioMirror::configure(const AudioMirrorConfig& c) {
    std::lock_guard<std::mutex> lk(gMx);
    if (c.device != gCfg.device || c.on != gCfg.on) { closeOut(); gErr.clear(); }
    gCfg = c;
    gOn = c.on;
    updateMute();
}

AudioMirrorConfig AudioMirror::config() {
    std::lock_guard<std::mutex> lk(gMx);
    return gCfg;
}

std::string AudioMirror::error() {
    std::lock_guard<std::mutex> lk(gMx);
    return gErr;
}

void AudioMirror::offer(const float* s, int frames, int rate) {
    if (!gOn.load(std::memory_order_relaxed) || frames <= 0) return;
    std::lock_guard<std::mutex> lk(gMx);
    if (!gCfg.on) return;
    if (!gSink) {
        if (gOut && gOpenRate != rate) closeOut();
        if (!gOut && !gFailed) {
            auto out = std::make_unique<AudioOut>();
            out->setDevice(gCfg.device);
            out->setMonitorRole(true);      // a copy is not "the mode's sound": it must not make a monitor yield
            out->setVolume(1.f);            // the level is applied here
            if (out->start(rate)) { gOut = std::move(out); gOpenRate = rate; gErr.clear(); }
            else { gFailed = true; gErr = "could not open the output device"; }
        }
        if (!gOut) { updateMute(); return; }
    }
    gBuf.resize((size_t)frames * 2);
    const float v = gCfg.volume;
    for (size_t i = 0; i < (size_t)frames * 2; i++) gBuf[i] = s[i] * v;
    if (gSink) gSink(gBuf.data(), frames, rate);
    else gOut->write(gBuf.data(), frames);
    updateMute();
}

bool AudioMirror::speakerMuted() { return gMuteSpk.load(std::memory_order_relaxed); }

void AudioMirror::setSink(std::function<void(const float*, int, int)> sink) {
    std::lock_guard<std::mutex> lk(gMx);
    gSink = std::move(sink);
    updateMute();
}

}  // namespace dect2
