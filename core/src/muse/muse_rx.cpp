// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// MUSE receiver (see muse_rx.h).
#include "dect2/muse/muse_rx.h"
#include "dect2/audio/audioout.h"
#include "dect2/muse/muse_audio.h"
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
    // sound (feed thread only, except the atomics)
    muse::MuseAudioDecoder adec;
    std::atomic<float> volume{0.5f};
    std::atomic<bool> muted{false}, silent{false};
    std::unique_ptr<AudioOut> audio;
    std::vector<float> inter;
    double rsPos = 0; float prevL = 0, prevR = 0;   // linear resampler to 48 kHz: position in input samples, last input frame

    // PCM of the decoder (interleaved 2 or 4 channels, 32 or 48 kHz) to stereo at 48 kHz, played like the TV receiver does
    void playSound() {
        const std::vector<int16_t> pcm = adec.take();
        if (pcm.empty() || silent.load()) return;
        const int nch = muse::audioChannels(adec.stats().mode), rate = muse::audioRate(adec.stats().mode);
        if (nch == 0) return;
        const size_t nf = pcm.size() / nch;
        inter.clear();
        const float k = 1.f / 32768.f;
        auto lr = [&](size_t i, float& l, float& r) {
            if (nch == 4) { l = 0.5f * (pcm[i * 4] + pcm[i * 4 + 2]) * k; r = 0.5f * (pcm[i * 4 + 1] + pcm[i * 4 + 3]) * k; }
            else { l = pcm[i * 2] * k; r = pcm[i * 2 + 1] * k; }
        };
        const double step = (double)rate / 48000.0;
        float l1, r1, l0 = prevL, r0 = prevR;
        double pos = rsPos;   // position between the previous frame (0) and frame i (1)
        size_t i = 0;
        lr(0, l1, r1);
        while (true) {
            if (pos >= 1.0) { pos -= 1.0; l0 = l1; r0 = r1; if (++i >= nf) break; lr(i, l1, r1); continue; }
            inter.push_back(l0 + (l1 - l0) * (float)pos); inter.push_back(r0 + (r1 - r0) * (float)pos);
            pos += step;
        }
        rsPos = pos; prevL = l0; prevR = r0;
        if (inter.empty()) return;
        if (!audio) { audio = std::make_unique<AudioOut>(); audio->start(48000); audio->setStartThreshold(48000 / 5); }
        audio->setVolume(volume.load()); audio->setMuted(muted.load());
        audio->write(inter.data(), (int)(inter.size() / 2));
    }

    void resetState() {
        std::lock_guard<std::mutex> lk(mu);
        demod.reset(); sync.reset();
        if (rate >= 20e6) {
            demod = std::make_unique<muse::MuseDemod>(muse::MuseDemod::Input::Iq, rate, devHz);
            sync = std::make_unique<muse::MuseSync>(demod->outRate());
        }
        rotPhase = 0; nextReport = 0; tNow = 0; pubFrame.reset(); framesOk = framesBad = 0; lastState = 0;
        adec.reset(); rsPos = 0; prevL = prevR = 0;
        if (audio) audio->flush();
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
        const muse::MuseAudioStats as = adec.stats();
        t.audioMode = (int)as.mode; t.audioChannels = muse::audioChannels(as.mode); t.audioRate = muse::audioRate(as.mode);
        t.audioErrors = as.rowsBad + as.erased;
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
            adec.feedFrame(f.levels.data());
            playSound();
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

void MuseReceiver::setVolume(float v) { p_->volume = v; }
void MuseReceiver::setMuted(bool m) { p_->muted = m; }
void MuseReceiver::setSilent(bool s) { p_->silent = s; }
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
