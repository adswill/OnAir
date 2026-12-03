// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The engine's two worker threads: the spectrum thread (feedSpectrum, spectrumLoop) and the analysis thread (analysisLoop) that
// moves samples from the ring into the active receiver.
#include "dect2/engine/engine.h"
#include "dect2/engine/spec_light.h"
#include "engine_internal.h"
#include "dect2/source/converter.h"
#include "dect2/net/share.h"
#include "dect2/power/power.h"
#include "dect2/engine/device_claims.h"
#include "dect2/hfdig/hfdig_ftx.h"
#include "dect2/hfdig/hfdig_kbd.h"
#include "dect2/engine/rate_choice.h"
#include "dect2/dvbt/dvbt.h"
#include "dect2/isdbt/isdbt.h"
#include "dect2/engine/modes.h"
#include "dect2/t2/t2rx.h"
#include <chrono>
#include "dect2/common/platform.h"
#include "dect2/common/threadpool.h"
#include "dect2/source/hw_time.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <cstdint>
#include <map>
#include <mutex>
#include <atomic>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace dect2 {

void Engine::feedSpectrum(const cf32* x, size_t n) {
    {
        std::lock_guard<std::mutex> lk(specQMu_);
        if (specQ_.size() >= 6) return;   // the display is statistical: when the spectrum thread is behind, skip a piece
        if (specFree_.empty()) specQ_.emplace_back(x, x + n);
        else { specQ_.push_back(std::move(specFree_.back())); specFree_.pop_back(); specQ_.back().assign(x, x + n); }
    }
    specQCv_.notify_one();
}

void Engine::spectrumLoop() {
    setThreadName("onair-spectrum");   // a copy of each block, dropped when behind: never slows the decoder
    setThreadPriority(ThreadPriority::High);   // the display stays smooth (macOS: a performance core)
    cpu::bindThread(cpuSpec_.load());
    std::vector<cf32> chunk;
    specLightStep_ = 0;
    speclight::State light;   // #734: step the automatic bins down when this thread uses over 60% of real time
    double busy = 0; auto winStart = std::chrono::steady_clock::now();
    for (;;) {
        cpu::tick();
        {
            std::unique_lock<std::mutex> lk(specQMu_);
            specQCv_.wait(lk, [this] { return specStop_ || !specQ_.empty(); });
            if (specQ_.empty()) return;   // stopping
            chunk = std::move(specQ_.front());
            specQ_.pop_front();
        }
        const auto a0 = std::chrono::steady_clock::now();
        if (const double sh = specShiftHz_.load(); sh != 0 && rate_.load() > 0) {   // the display range moved (a sound card's audio range centred): the decoders never see this
            const double w = 2 * 3.14159265358979323846 * sh / rate_.load();
            for (cf32& v : chunk) {
                v *= cf32((float)std::cos(specPhase_), (float)std::sin(specPhase_));
                specPhase_ += w;
                if (specPhase_ > 3.14159265358979) specPhase_ -= 2 * 3.14159265358979323846;
                else if (specPhase_ < -3.14159265358979) specPhase_ += 2 * 3.14159265358979323846;
            }
        }
        analyzer_.feed(chunk.data(), chunk.size());
        zoom_.feed(chunk.data(), chunk.size());   // the zoom spectrum (nothing when off)
        const auto a1 = std::chrono::steady_clock::now();
        const double dt = std::chrono::duration<double>(a1 - a0).count();
        tSpec_ += dt; busy += dt;
        if (const double wall = std::chrono::duration<double>(a1 - winStart).count(); wall >= 1.0) {
            const int before = light.step;
            speclight::update(light, busy / wall);
            busy = 0; winStart = a1;
            if (light.step != before) {
                specLightStep_ = light.step;
                if (specFft_.load() <= 0) analyzer_.resize(autoSpecBins());   // only the automatic size follows; a chosen one stays
            }
        }
        {   // the block's storage goes back for the next one
            std::lock_guard<std::mutex> lk(specQMu_);
            if (specFree_.size() < 8) specFree_.push_back(std::move(chunk));
        }
        chunk = std::vector<cf32>();
    }
}

// ---- 4.0: the receiver on its own thread (engine.h, docs/PERF-4.0.md) -------------------------------------------------------------------

namespace { std::atomic<int> gRxThreadMode{0}; }
void Engine::setRxThreadMode(int m) { gRxThreadMode = m < 0 || m > 2 ? 0 : m; }
int Engine::rxThreadMode() { return gRxThreadMode.load(); }

// On or off for this run: decided once, when the analysis thread starts (a new start() decides again)
void Engine::rxPipeStart() {
    bool on;
    const char* env = getenv("ONAIR_RX_THREAD");
    if (env && *env) on = atoi(env) != 0;
    else if (gRxThreadMode.load() == 1) on = true;
    else if (gRxThreadMode.load() == 2) on = false;
    else on = std::thread::hardware_concurrency() >= 4 && std::max(srcRate_, rate_.load()) >= 4e6 && !power::lowPower();
    if (on && !threadingEnabled()) on = false;   // DECT2_THREADS=0: everything on the calling thread
    rxPipeCpuNs_ = 0; rxPipeCpuSeen_ = 0; pendingRaw_ = 0;
    if (on) rxPipe_ = std::make_unique<StagePipeline<RxBlock>>("onair-receiver", [this](RxBlock&& b) { rxPipeRun(std::move(b)); }, 4, QueuePolicy::Block);
    rxPipeOn_ = (bool)rxPipe_;
    if (rxPipe_) log("the receiver runs on its own thread, behind the front end");
}

void Engine::rxPipeStop() {
    if (!rxPipe_) return;
    rxPipe_->flush();
    rxPipe_.reset();   // joins the stage thread
    rxPipeOn_ = false;
}

// Waits until every block handed over has gone through the receiver. The wait counts as the receive path's time (the load and the overflow
// classification see a receiver that is behind, not an idle front end).
void Engine::rxPipeFlush() {
    if (!rxPipe_) return;
    const auto a0 = std::chrono::steady_clock::now();
    rxPipe_->flush();
    tRx_ += std::chrono::duration<double>(std::chrono::steady_clock::now() - a0).count();
    const uint64_t pc = rxPipeCpuNs_.load(std::memory_order_relaxed);
    tRxCpu_ += (double)(pc - rxPipeCpuSeen_) * 1e-9;
    rxPipeCpuSeen_ = pc;
}

void Engine::rxPipeRun(RxBlock&& b) {
    thread_local bool named = false;
    if (!named) {   // the stage thread: the same standing as the analysis thread, its CPU to the decoder account
        named = true;
        setThreadName("onair-receiver");
        setThreadPriority(ThreadPriority::Realtime);
        cpu::bindThread(cpuDec_.load());
    }
    const uint64_t c0 = cpu::threadNs();
    if (b.raw) hwtime::board().consumed(&ring_, b.raw);
    if (!b.x.empty()) feedReceiver(b.mode, b.x.data(), b.x.size());
    rxPipeCpuNs_.fetch_add(cpu::threadNs() - c0, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lk(rxFreeMu_);
    if (rxFree_.size() < 8) rxFree_.push_back(std::move(b.x));
}

void Engine::analysisLoop() {
    setThreadName("onair-analysis");
    setThreadPriority(ThreadPriority::Realtime); // the sample path must never wait for decoders or the UI
    cpu::bindThread(cpuFront_.load());           // ingest() charges the receiver's part to the decoder account
    std::vector<cf32> buf(1 << 16);
    auto next = std::chrono::steady_clock::now();
    SpectrumFrame f;
    uint64_t rxSeq = 0;
    rxStartNs_ = steadyNs();
    rxPipeStart();
    while (!stopReq_) {
        rxPipeFlush();   // the receiver has had every block before it is reset or read (a no-op when it runs on this thread)
        if (resetReq_.exchange(false)) {
            applyReset(); rxSeq = 0;
            for (auto& q : modeSeq_) q = 0;   // a reset receiver starts its report numbers again from 0: without this its reports would be ignored until it passed the old number (a retune froze TETRAPOL)
        }
        size_t n;
        catchUp();
        {   // the fast scan's pre-roll goes into the receiver first
            std::vector<cf32> pre;
            { std::lock_guard<std::mutex> lk(primeMu_); pre.swap(prime_); }
            for (size_t o = 0; o < pre.size(); o += buf.size()) { const size_t m = std::min(buf.size(), pre.size() - o); std::copy(pre.begin() + o, pre.begin() + o + m, buf.begin()); ingest(buf.data(), m); }
        }
        while ((n = ring_.read(buf.data(), buf.size())) > 0) { ingest(buf.data(), n); if (std::chrono::steady_clock::now() > next + std::chrono::milliseconds(250)) break; } // keep publishing spectrum/telemetry even when the receiver is behind
        // 30 spectrum / telemetry updates a second; half of that in Low power mode, a few a second while the window is hidden and the user chose to save power
        next += std::chrono::milliseconds(power::pauseWhenHidden() ? 200 : power::lowPower() ? 66 : 33);
        rxPipeFlush();   // telemetry, the radio watch and the mode switches below see the receiver as on one thread
        watchRadio();
        checkDelivery();
        syncMultiTv();
        syncWideAll();
        syncSmartCube();
        loopMarks_.push(steadyNs(), tRx_, tRxCpu_, nSamp_);   // the loop's own figures for the overflow classification (overflow_cause.h)
        if (ring_.dropped() != ringDroppedSeen_.load()) noteRingLoss();
        {   // the receiver's load: its time on this thread against the signal time it handled, over about two seconds
            const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
            if (loadT_ == 0 || nSamp_ < loadSamp_) { loadT_ = now; loadRx_ = tRx_; loadRxCpu_ = tRxCpu_; loadSamp_ = nSamp_; }
            else if (now - loadT_ >= 2.0) {
                const double sig = (nSamp_ - loadSamp_) / std::max(1.0, rate_.load());
                if (sig > 0.05) { loadPct_ = (float)(100.0 * (tRx_ - loadRx_) / sig); cpuPct_ = (float)(100.0 * (tRxCpu_ - loadRxCpu_) / sig); }
                loadT_ = now; loadRx_ = tRx_; loadRxCpu_ = tRxCpu_; loadSamp_ = nSamp_;
            }
        }
        {
            RxTelemetry t;
            const bool dvbt = activeStd_.load() == 1;
            if (mtvActive_.load() && mtvOther_.load() >= 0 && activeStd_.load() == mtvOther_.load()) {   // Whole span of a standard with its own telemetry branch below
                if (auto m = mtvGet()) {
                    RxTelemetry mt;
                    if (m->poll(mt)) {
                        mt.tvChannels = m->channels();
                        std::lock_guard<std::mutex> lk(rxMu_);
                        publishRx(std::move(mt));
                    }
                }
            } else if (activeStd_.load() == 2) {
                AtscTelemetry at;
                if (rxA_.telemetry(at, atscSeq_)) {
                    atscSeq_ = at.seq;
                    t.standard = 2;
                    t.atsc = at;
                    t.seq = at.seq;
                    t.state = at.fieldSync ? 2 : at.segSync ? 1 : 0;
                    t.cfoHz = at.cfoHz; t.sroPpm = at.sroPpm;
                    t.dataValid = at.fieldSync && at.eqTrained;
                    t.dataSnrDb = (float)at.snrDb;
                    t.blocksOk = at.rsClean + at.rsCorrected;
                    t.blocksBad = at.rsFailed;
                    t.rateOk = rxA_.rateOk();
                    logAtscEvents(t);
                    std::lock_guard<std::mutex> lk(rxMu_);
                    publishRx(std::move(t));
                }
            } else if (activeStd_.load() == 5) {
                if (rxI_.telemetry(t, rxSeq)) {
                    rxSeq = t.seq;
                    logIsdbtEvents(t);
                    std::lock_guard<std::mutex> lk(rxMu_);
                    publishRx(std::move(t));
                }
            } else if (activeStd_.load() == 4) {
                Atsc3Telemetry at;
                if (rxA3_.telemetry(at, atsc3Seq_)) {
                    atsc3Seq_ = at.seq;
                    t.standard = 4;
                    t.seq = at.seq;
                    t.state = at.locked ? 2 : at.bootstraps > 0 ? 1 : 0;
                    t.cfoHz = at.cfoHz;
                    t.dataValid = at.locked && at.serviceReady;
                    t.blocksOk = at.bbPackets - at.bbBad; t.blocksBad = at.bbBad;
                    // the frame's own SNR (from its pilots): what the status line shows and what Auto gain climbs on, as with the other TV modes
                    if (at.locked && at.frame.valid && at.frame.snrValid) t.dataSnrDb = (float)at.frame.snrDb;
                    t.rateOk = true;
                    logAtsc3Events(at);
                    {
                        std::lock_guard<std::mutex> lk(atsc3Mu_);
                        atsc3Tel_ = at;
                    }
                    std::lock_guard<std::mutex> lk(rxMu_);
                    publishRx(std::move(t));
                }
            } else if (activeStd_.load() == 3) {
                DabTelemetry dt;
                if (rxD_.telemetry(dt, dabSeq_)) {
                    dabSeq_ = dt.seq;
                    // a DMB video service plays like a TV service: the player follows the selected DMB sub-channel (a new one starts afresh)
                    if (dt.dmb.sub != dmbSub_) {
                        if (dmbSub_ >= 0) player_.select(-1);
                        dmbSub_ = dt.dmb.sub;
                        if (dmbSub_ >= 0) {
                            { std::lock_guard<std::mutex> lk(tsMu_); demux_.reset(); tsSnap_ = TsSnapshot(); }
                            player_.select(DmbRemux::kProgram);
                        }
                    }
                    t.standard = 3;
                    t.seq = dt.seq;
                    t.state = dt.state;
                    t.cfoHz = dt.cfoHz;
                    t.dataValid = dt.ensemble && dt.ficRecentOk > 0;
                    t.dataSnrDb = (float)dt.snrDb;
                    t.blocksOk = dt.fibOk; t.blocksBad = dt.fibBad;
                    t.rateOk = true;
                    t.dab = std::move(dt);
                    logDabEvents(t);
                    std::lock_guard<std::mutex> lk(rxMu_);
                    publishRx(std::move(t));
                }
            } else if (activeStd_.load() == 6) {
                FmTelemetry ft;
                if (rxFm_.telemetry(ft, fmSeq_)) {
                    fmSeq_ = ft.seq;
                    t.standard = 6;
                    t.seq = ft.seq;
                    t.state = ft.state;
                    t.cfoHz = ft.cfoHz;
                    t.dataValid = ft.state >= 1;
                    t.dataSnrDb = ft.snrDb;
                    t.rateOk = true;
                    t.fm = std::move(ft);
                    std::lock_guard<std::mutex> lk(rxMu_);
                    publishRx(std::move(t));
                }
            } else if (mtvActive_.load() && mtvMatches(activeStd_.load())) {
                if (auto m = mtvGet()) {
                    RxTelemetry mt;
                    if (m->poll(mt)) {
                        mt.tvChannels = m->channels();
                        std::lock_guard<std::mutex> lk(rxMu_);
                        publishRx(std::move(mt));
                    }
                }
            } else if (const int pm = pollMode(activeStd_.load(), t, modeSeq_); pm >= 0) {
                if (pm == 1) { std::lock_guard<std::mutex> lk(rxMu_); publishRx(std::move(t)); }
                if (stdReq_.load()) {   // another receiver asked for while running, without a restart (the P25 follower hopping to a Phase 2 channel)
                    const int was = activeStd_.load();
                    autoSelect(rxTel_, false);
                    if (activeStd_.load() != was) placeReceiverAsPrimary(activeStd_.load());
                }
            } else if (dvbt ? rxT_.telemetry(t, rxSeq) : rx_.telemetry(t, rxSeq)) {
                rxSeq = t.seq;
                if (dvbt) logDvbtEvents(t); else logRxEvents(t);
                if (dvbt) {   // DVB-H: the TPS says whether the MPE sections carry real-time parameters; the datagram counts go with the report
                    std::lock_guard<std::mutex> lk(tsMu_);
                    mpe_.setRealTimeParams(t.dvbt.dvbh && (t.dvbt.timeSlicing || t.dvbt.mpeFec));
                    const mpe::Stats& ms = mpe_.stats();
                    t.dvbt.mpePid = ms.pid; t.dvbt.mpeDatagrams = ms.datagrams; t.dvbt.mpeRowsCorrected = ms.rowsCorrected; t.dvbt.mpeRowsFailed = ms.rowsFailed;
                }
                autoSelect(t, dvbt && (t.dvbt.tpsOk || t.dvbt.fecSync));
                std::lock_guard<std::mutex> lk(rxMu_);
                publishRx(std::move(t));
            } else autoSelect(rxTel_, dvbt && rxTel_.dvbt.tpsOk);
        }
        if (analyzer_.takeFrame(f)) {
            if (src_ && !f.dbfs.empty()) { static thread_local WideLine wl; if (src_->wideSpectrum(f.dbfs.size(), wl) && wl.db.size() == f.dbfs.size()) f.dbfs = wl.db; }   // a KiwiSDR: its own waterfall, not the 12 kHz of IQ
            {
                std::lock_guard<std::mutex> lk(specMu_);
                spec_ = f;
            }
            bandwidthStep(f, rxTel_, activeStd_.load() == 1 && rxTel_.dvbt.tpsOk);
        }
        {   // the zoom spectrum's frame (docs/WATERFALL-4.0.md)
            static thread_local ZoomFrame zf;
            if (zoom_.takeFrame(zf)) { std::lock_guard<std::mutex> lk(zoomMu_); std::swap(zoomFrame_, zf); }
        }
        // keep reading while we wait so the ring never fills. Between pieces the thread sleeps until about 5 ms of signal is there (the
        // radio's write wakes it) or the next telemetry tick: an idle radio costs no wake-ups, a slow one one per USB transfer.
        const size_t minN = (size_t)std::clamp(srcRate_ * 0.005, 1.0, (double)buf.size());
        while (!stopReq_) {
            const auto now = std::chrono::steady_clock::now();
            if (now >= next) break;
            catchUp();
            size_t m = ring_.read(buf.data(), buf.size());
            if (m) ingest(buf.data(), m);
            else ring_.waitData(minN, std::chrono::duration_cast<std::chrono::microseconds>(next - now));
        }
    }
    rxPipeStop();
}

}   // namespace dect2
