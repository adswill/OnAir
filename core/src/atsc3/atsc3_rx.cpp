// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/common/diag.h"
#include "dect2/dsp/simd.h"
#include "dect2/common/stage_prof.h"
#include "dect2/common/thread_name.h"
#include <deque>
#include "dect2/atsc3/atsc3_rx.h"
#include <algorithm>
#include <chrono>
#include "dect2/common/timecompat.h"

namespace dect2 {

using namespace atsc3;

namespace {
double wallNow() { return dect2::steadyNowSec(); }
}

Atsc3Rx::Atsc3Rx() {}

Atsc3Rx::~Atsc3Rx() { stop(); }

void Atsc3Rx::configure(double rate) {
    stop();
    rate_ = rate;
    start();
}

void Atsc3Rx::start() {
    if (rate_ <= 0) {
        DIAG_DEBUG(994974, "The ATSC 3.0 receiver was not started because no sample rate is set (%.0f), so it stays idle.", rate_);
        return;
    }
    rx_.reset(new Atsc3Receiver());
    rx_->remux().setRealtime(paced_);
    sync_.reset(new Atsc3Sync(rate_, rx_.get()));
    sync_->setThreads(std::max(2, std::min(4, (int)std::thread::hardware_concurrency() / 2)));
    if (allPlps_) rx_->setDecodeAllPlps(true);
    if (guideOnly_) rx_->setGuideOnly(true);
    else if (want_ >= 0) rx_->selectService(want_); else rx_->setAutoSelect(true);
    stop_ = false;
    queued_ = 0;
    lost_ = 0;
    q_.clear();
    busySec_ = 0; signalSec_ = 0; lastFrameWall_ = 0; lastFrames_ = 0; tsBytes_ = 0;
    { std::lock_guard<std::mutex> lk(tmu_); tel_ = Atsc3Telemetry(); }
    worker_ = dect2::namedThread("onair-a3wk", [this] { worker(); });
    pump_ = dect2::namedThread("onair-a3pump", [this] { pump(); });
}

void Atsc3Rx::stop() {
    if (stop_.exchange(true) && !worker_.joinable() && !pump_.joinable()) return;
    cv_.notify_all();
    cvSpace_.notify_all();
    if (worker_.joinable()) worker_.join();
    if (sync_) sync_->flush();   // frames still being decoded on the worker threads reach the receiver before it is stopped
    if (rx_) rx_->stop();   // wakes the transport stream reader
    if (pump_.joinable()) pump_.join();
    sync_.reset();
    rx_.reset();
}

void Atsc3Rx::reset() {
    if (rate_ <= 0) return;
    stop();
    start();
}

void Atsc3Rx::feed(const cf32* x, size_t n) {
    if (stop_) return;
    DECT2_STAGE("a3.input");
    std::unique_lock<std::mutex> lk(mu_);
    if (blocking_) {
        const size_t cap = (size_t)(rate_ * 1.5);   // a second and a half of samples may wait
        while (queued_ > cap && !stop_) cvSpace_.wait_for(lk, std::chrono::milliseconds(20));
        if (stop_) return;
    } else if (const size_t cap = (size_t)(rate_ * std::max(0.5, queueSec_.load())); queued_ + n > cap && !q_.empty()) {
        // Behind by more than the queue holds: the oldest samples go in one piece, down to a quarter of the queue, not a block at a time.
        // Every dropped block cut a frame, a cut frame decodes to nothing at the full cost of its LDPC words, and the decoder fell further
        // behind until nothing decoded. One gap costs the frames it covers: the synchroniser is told how many samples are missing,
        // goes straight to the next bootstrap and restarts the time interleavers.
        size_t lost = 0;
        long blocks = 0;
        while (!q_.empty() && queued_ + n > cap / 4) { lost += q_.front().size(); queued_ -= q_.front().size(); q_.pop_front(); blocks++; }
        lost_ += lost;
        dropped_ += blocks;
        droppedSec_ = droppedSec_ + (double)lost / rate_;
        DIAG_EVERY(294979, 10.0, "The ATSC 3.0 decoder fell %.1f s behind the incoming samples, so %.1f s of signal were dropped (%.1f s so far) and decoding goes on from the next frame.", (double)(queued_ + lost) / rate_, (double)lost / rate_, droppedSec_.load());
    }
    q_.emplace_back(x, x + n);
    queued_ += n;
    cv_.notify_one();
}

void Atsc3Rx::selectService(int id) {
    want_ = id;
    if (rx_ && id >= 0) rx_->selectService(id);
    if (rx_ && id < 0) rx_->setAutoSelect(true);
}

void Atsc3Rx::setDecodeAllPlps(bool on) {
    allPlps_ = on;
    if (rx_) rx_->setDecodeAllPlps(on);
}

void Atsc3Rx::autoSelect() {
    if (!rx_ || guideOnly_ || rx_->selectedService() >= 0) return;
    for (auto& s : rx_->services()) {
        if (s.category == 1 && !s.hidden && (s.slsProtocol == 1 || s.slsProtocol == 2)) { rx_->selectServiceIfNone(s.serviceId); return; }
    }
}

void Atsc3Rx::worker() {
    DenormalsOff ftz;   // x86: no microcode assists on denormal values (nothing elsewhere)
    double lastTel = 0, lastGuide = 0;
    size_t guideFragments = 0;
    std::shared_ptr<const std::map<int, std::vector<EpgEvent>>> guide;
    while (!stop_) {
        std::vector<cf32> blk;
        bool have = false;
        size_t lost = 0;
        {
            std::unique_lock<std::mutex> lk(mu_);
            cv_.wait_for(lk, std::chrono::milliseconds(100), [&] { return stop_ || !q_.empty(); });
            if (stop_) break;
            if (!q_.empty()) {
                blk = std::move(q_.front());
                q_.pop_front();
                queued_ -= blk.size();
                lost = lost_;   // dropped between the block taken last and this one
                lost_ = 0;
                have = true;
                cvSpace_.notify_all();
            }
        }
        if (have) {
            const double t0 = wallNow();
            DECT2_STAGE_VAR(stSync, "a3.sync");
            if (lost) sync_->skip(lost);
            sync_->push(blk.data(), blk.size());
            stSync.stop();
            const double dt = wallNow() - t0;
            // the load over about the last ten seconds of signal
            busySec_ = busySec_ + dt;
            signalSec_ = signalSec_ + (double)blk.size() / rate_;
            if (signalSec_ > 10.0) { busySec_ = busySec_ * 0.5; signalSec_ = signalSec_ * 0.5; }
        }
        // also while no samples arrive: frames still being decoded on the worker threads commit after the last block (the end of a file, a
        // radio that stopped), and their services and counts must still be selected and shown
        autoSelect();
        const double now = wallNow();
        if (now - lastTel > 0.1) {
            lastTel = now;
            Atsc3Telemetry t;
            auto ss = sync_->stats();
            auto rs = rx_->stats();
            t.locked = ss.frames > 0 && ss.frames > lastFrames_ ? true : tel_.locked;
            if (ss.frames > lastFrames_) { lastFrames_ = ss.frames; lastFrameWall_ = now; }
            t.secSinceFrame = lastFrameWall_ > 0 ? now - lastFrameWall_ : 1e9;
            t.locked = t.secSinceFrame < 1.5;
            if (tel_.locked && !t.locked) DIAG_DEBUG_EVERY(560652, 10.0, "No ATSC 3.0 frame was decoded for %.1f seconds, so the receiver reports that it lost lock and waits for the next bootstrap.", t.secSinceFrame);
            t.cfoHz = ss.cfoHz; t.bootstraps = ss.bootstraps; t.frames = ss.frames; t.framesFailed = rs.framesFailed;
            t.bbPackets = rs.bbPackets; t.bbBad = rs.bbBad; t.alpPackets = rs.alpPackets; t.udp = rs.udp; t.llsTables = rs.llsTables; t.routeObjects = rs.routeObjects;
            t.alpCompressedIp = rs.alpCompressedIp; t.alpSignaling = rs.alpSignaling; t.llsSigned = rs.llsSigned; t.slsObjects = rs.slsObjects; t.slsTables = rs.slsTables;
            t.services = rx_->services();
            t.alerts = rx_->alerts();
            t.selected = rx_->selectedService();
            t.serviceReady = rx_->serviceReady();
            t.frame = rx_->frameInfo();
            {   // joining the guide's fragments costs more than the rest of the telemetry: only when fragments came, and at once when it is whole
                const size_t nf = rx_->guideFragments();
                const bool whole = nf > 0 && rx_->guideComplete();
                if (nf != guideFragments && (whole || now - lastGuide > 1.0)) {
                    lastGuide = now;
                    guideFragments = nf;
                    auto g = std::make_shared<std::map<int, std::vector<EpgEvent>>>(rx_->guide());
                    if (!g->empty()) guide = std::move(g);
                }
                t.guide = guide;
                t.guideFragments = nf;
                t.guideComplete = whole && nf == guideFragments && guide;
            }
            t.bsid = rx_->bsid();
            t.tsBytes = tsBytes_;
            t.droppedBlocks = dropped_;
            t.droppedSec = droppedSec_;
            t.plpMask = rx_->plpDecodeMask();
            t.plpsLeftOut = rs.plpsLeftOut;
            t.load = signalSec_ > 0 ? busySec_ / signalSec_ : 0;
            t.seq = ++seq_;
            std::lock_guard<std::mutex> lk(tmu_);
            tel_ = std::move(t);
        }
    }
}

void Atsc3Rx::pump() {
    // The transport stream in whole packets. The remuxer delivers a segment's worth of packets at once, so the stream time handed on is the wall
    // clock time since the last call, also when nothing came: the bit rate shown is then an average, not the rate of a burst.
    std::vector<uint8_t> buf(188 * 256), acc;
    double last = wallNow();
    std::deque<std::pair<double, double>> win;
    while (!stop_) {
        Atsc3Receiver* r = rx_.get();
        if (!r) break;
        int n = r->readTsTimed(buf.data(), (int)buf.size(), 100);
        if (n < 0) break;
        if (n > 0) acc.insert(acc.end(), buf.begin(), buf.begin() + n);
        size_t start = 0;
        while (start < acc.size() && acc[start] != 0x47) start++;
        if (start) acc.erase(acc.begin(), acc.begin() + start);
        const size_t whole = acc.size() / 188 * 188;
        const double now = wallNow();
        if (whole || now - last >= 2.0) {   // empty gaps between segment bursts are not reported, so the bitrate display does not sag to zero
            // segments arrive in bursts; report the rate over the last two seconds so the display does not spike
            double secs = std::min(2.0, now - last);
            last = now;
            tsBytes_ += (long)whole;
            win.push_back({now, (double)whole});
            while (!win.empty() && now - win.front().first > 2.0) win.pop_front();
            double wb = 0;
            for (auto& w : win) wb += w.second;
            if (whole && wb > 0) secs = std::max(secs, std::min(2.0, whole / wb * 2.0));
            if (cb_) cb_(acc.data(), whole / 188, secs);
            acc.erase(acc.begin(), acc.begin() + whole);
        }
    }
}

bool Atsc3Rx::telemetry(Atsc3Telemetry& t, uint64_t lastSeq) {
    std::lock_guard<std::mutex> lk(tmu_);
    if (tel_.seq <= lastSeq) return false;
    t = tel_;
    return true;
}

} // namespace dect2
