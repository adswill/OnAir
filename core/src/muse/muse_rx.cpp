// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// MUSE receiver (see muse_rx.h).
#include "dect2/muse/muse_rx.h"
#include "dect2/muse/muse_demod.h"
#include "dect2/muse/muse_picture.h"
#include "dect2/muse/muse_sync.h"
#include "dect2/muse/muse_tel.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <vector>

namespace dect2 {

struct MuseReceiver::Impl {
    std::mutex mu;
    double rate = 0, offsetHz = 0, devHz = 1.9e6;
    std::atomic<bool> resetReq{true};
    std::function<void(const std::string&)> log;
    MuseTelemetry pub;
    std::shared_ptr<const AtvFrame> pubFrame;
    uint64_t frameSeq = 0, telSeq = 0, framesOk = 0, framesBad = 0;
    int lastState = 0;
    // streaming state (feed thread only)
    std::unique_ptr<muse::MuseDemod> demod;
    std::unique_ptr<muse::MuseSync> sync;
    double rotPhase = 0;
    std::vector<std::complex<float>> mixed;
    std::vector<float> bb;
    double nextReport = 0, tNow = 0;

    void resetState() {
        std::lock_guard<std::mutex> lk(mu);
        demod.reset(); sync.reset();
        if (rate >= 20e6) {
            demod = std::make_unique<muse::MuseDemod>(muse::MuseDemod::Input::Iq, rate, devHz);
            sync = std::make_unique<muse::MuseSync>(demod->outRate());
        }
        rotPhase = 0; nextReport = 0; tNow = 0; pubFrame.reset(); framesOk = framesBad = 0; lastState = 0;
        pub = MuseTelemetry(); pub.seq = ++telSeq; pub.inputRate = rate;
    }

    void report(bool force) {
        if (!sync) return;
        const muse::MuseSyncStats st = sync->stats();
        MuseTelemetry t = pub;
        t.lines = st.lines; t.missed = st.missed; t.frames = st.frames; t.locks = st.locks; t.reanchors = st.reanchors;
        t.syncQuality = st.lines ? 1.f - (float)st.missed / (float)st.lines : 0.f;
        t.lineErrPpm = (st.periodRatio - 1.0) * 1e6;
        t.state = !st.locked ? 0 : (st.frames > 0 && t.dataValid) ? 2 : 1;
        t.blocksOk = framesOk; t.blocksBad = framesBad;
        t.snrDb = st.locked ? std::max(0.f, 40.f * t.syncQuality - 4.f * std::min<float>(10.f, (float)framesBad)) : 0.f;
        t.inputRate = rate;
        std::lock_guard<std::mutex> lk(mu);
        if (!force && t.state == pub.state && t.frames == pub.frames && t.lines - pub.lines < 100000) return;
        t.seq = ++telSeq;
        pub = t;
        if (t.state != lastState && log) log(t.state == 2 ? "MUSE: locked" : t.state == 1 ? "MUSE: line sync found" : "MUSE: signal lost");
        lastState = t.state;
    }

    void feed(const cf32* x, size_t n) {
        const cf32* in = x;
        if (offsetHz != 0) {
            mixed.resize(n);
            const double w = -2.0 * M_PI * offsetHz / rate;
            for (size_t i = 0; i < n; i++) { const double p = rotPhase + w * (double)i; mixed[i] = x[i] * std::complex<float>((float)std::cos(p), (float)std::sin(p)); }
            rotPhase = std::fmod(rotPhase + w * (double)n, 2.0 * M_PI);
            in = mixed.data();
        }
        bb.clear();
        demod->process(in, n, bb);
        sync->process(bb.data(), bb.size());
        for (muse::MuseSyncFrame& f : sync->take()) {
            const bool ok = f.levelsOk && f.pulseOk;
            ok ? framesOk++ : framesBad++;
            muse::MuseRgba pic = muse::musePicture(f.levels, f.ctrl);
            auto af = std::make_shared<AtvFrame>();
            af->width = pic.w; af->height = pic.h; af->fieldRate = 60; af->colour = true;
            af->rgba = std::move(pic.rgba);
            const int mi = f.ctrl[0].motionInfo.value_or(-1);
            std::lock_guard<std::mutex> lk(mu);
            af->seq = ++frameSeq;
            pubFrame = af;
            pub.dataValid = ok; pub.levelsOk = f.levelsOk; pub.pulseOk = f.pulseOk; pub.fieldMotion = mi;
        }
        tNow += (double)n / rate;
        report(false);
    }
};

MuseReceiver::MuseReceiver() : p_(new Impl) {}
MuseReceiver::~MuseReceiver() = default;
void MuseReceiver::configure(double r) { { std::lock_guard<std::mutex> lk(p_->mu); p_->rate = r; } p_->resetReq = true; }
void MuseReceiver::setSignalOffset(double hz) { std::lock_guard<std::mutex> lk(p_->mu); p_->offsetHz = hz; }
void MuseReceiver::setDeviationHz(double hz) { { std::lock_guard<std::mutex> lk(p_->mu); p_->devHz = hz; } p_->resetReq = true; }
bool MuseReceiver::ready() const { std::lock_guard<std::mutex> lk(p_->mu); return p_->rate >= museTuning().minSampleRate - 1; }
void MuseReceiver::reset() { p_->resetReq = true; }

void MuseReceiver::feed(const cf32* x, size_t n) {
    Impl& m = *p_;
    if (m.resetReq.exchange(false)) m.resetState();
    if (!m.demod || n == 0) return;
    m.feed(x, n);
}

bool MuseReceiver::telemetry(MuseTelemetry& out, uint64_t lastSeq) {
    std::lock_guard<std::mutex> lk(p_->mu);
    if (p_->pub.seq <= lastSeq) return false;
    out = p_->pub;
    return true;
}

std::shared_ptr<const AtvFrame> MuseReceiver::frame(uint64_t& lastSeq) {
    std::lock_guard<std::mutex> lk(p_->mu);
    if (!p_->pubFrame || p_->pubFrame->seq <= lastSeq) return nullptr;
    lastSeq = p_->pubFrame->seq;
    return p_->pubFrame;
}

void MuseReceiver::setLogCallback(std::function<void(const std::string&)> cb) { std::lock_guard<std::mutex> lk(p_->mu); p_->log = std::move(cb); }

ModeTuning museTuning() {
    ModeTuning t;
    t.stdMode = 910; t.id = "muse"; t.name = "MUSE";
    t.minMhz = 50; t.maxMhz = 6000; t.defMhz = 1200.0;   // satellite first IF behind an LNB (BS-4 was 12 GHz)
    t.sampleRate = 32e6;
    t.basebandHz = 32e6;
    t.bandwidthMhz = 27;
    t.minSampleRate = 20e6;
    return t;
}

} // namespace dect2
