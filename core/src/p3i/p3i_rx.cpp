// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// PilotAware P3i receiver. The signal is mixed to the centre, resampled to 307.2 ksps (8 samples per bit), low-passed (+-28 kHz), FM discriminated,
// and the discriminator output is integrated over one bit at every sample position. The 32 bits "AA AA b4 2b" are hunted at every phase (both
// polarities, up to 2 errors); the best phase of a group of matches reads the 31 bytes after the sync, then the net ID, length, seed, CRC-8 and the
// payload's own checks (see p3i_proto.h) decide. The frame facts come from the public SoftRF source (Linar Yusupov, GPL-3.0-or-later).
#include "dect2/p3i/p3i_rx.h"
#include "dect2/dsp/exact_resampler.h"
#include "dect2/p3i/p3i_proto.h"
#include "dect2/results/results_io.h"
#include "dect2/p3i/p3i_tel.h"
#include <algorithm>
#include <cmath>
#include <deque>
#include <mutex>
#include <unordered_map>

namespace dect2 {

namespace {
constexpr double kWorkRate = 307200.0;
constexpr int kSps = 8;
constexpr int kRing = 4096;
constexpr int kBits = p3i::kAfterSync * 8;
constexpr uint32_t kPat = 0xAAAAb42bu;
constexpr int kTaps = 97;
constexpr size_t kBlock = 4096;

int pop(uint32_t v) { return __builtin_popcount(v); }

struct Rec {
    P3iAircraft a;
    double lastSeen = 0, lastTrack = -1e9;
};
} // namespace

struct P3iReceiver::Impl {
    std::mutex procMu, telMu;
    std::function<void(const std::string&)> log;
    double fs = 0, offHz = 0, phase = 0;
    bool isReady = false;
    ExactResampler rs;
    bool rsPass = true;
    std::vector<cf32> mixb, ys;
    float taps[kTaps] = {};
    cf32 hist[kTaps] = {};
    int hpos = 0;
    cf32 prev = cf32(1.f, 0.f);
    int64_t n = 0;                 // work samples since the start
    float dring[kSps] = {};
    float S = 0, dsum = 0;
    float d256[256] = {};
    float rawring[kRing] = {};
    float mring[kRing] = {};
    float sring[kRing] = {};
    float pring[kRing] = {};
    uint32_t reg[kSps] = {};
    // sync group
    bool grpOpen = false; int64_t grpN0 = 0, bestN = 0; int bestErr = 99; float bestConf = 0; bool bestInv = false;
    struct Job { int64_t endN; bool inv; };
    std::deque<Job> jobs;
    int64_t inhibitUntil = 0;
    // noise
    double blkSum = 0; size_t blkN = 0; std::deque<double> blocks; double nf = 0;
    // results
    bool refValid = false; double refLat = 0, refLon = 0;
    double expirySec = 120;
    std::unordered_map<uint32_t, Rec> rec;
    P3iTelemetry t;
    uint64_t seq = 0;
    double lastGood = -1e9, lastSync = -1e9;
    float levelEma = 0; bool levelInit = false;
    double lastPub = -1; uint64_t pubCount = 0;

    void say(const std::string& s) { if (log) log(s); }
    double now() const { return fs > 0 ? (double)n / kWorkRate : 0; }

    void configure(double rate) {
        fs = rate; isReady = false;
        if (fs < p3iTuning().minSampleRate - 1) return;
        rsPass = std::fabs(fs - kWorkRate) < 0.01;
        if (!rsPass && !rs.configure(fs, kWorkRate)) return;
        const double fc = 28000.0 / kWorkRate;
        double sum = 0;
        for (int i = 0; i < kTaps; i++) {
            const double m = i - (kTaps - 1) / 2.0;
            const double s = m == 0 ? 2 * fc : std::sin(2 * M_PI * fc * m) / (M_PI * m);
            const double w = 0.54 - 0.46 * std::cos(2 * M_PI * i / (kTaps - 1));
            taps[i] = (float)(s * w); sum += taps[i];
        }
        for (float& f : taps) f = (float)(f / sum);
        isReady = true;
        resetState();
        say("P3i: listening on 869.525 MHz");
    }

    void resetState() {
        if (!rsPass) rs.reset();
        phase = 0; prev = cf32(1.f, 0.f); n = 0; S = 0; dsum = 0; hpos = 0;
        for (float& f : d256) f = 0;
        for (float& f : rawring) f = 0;
        for (float& f : mring) f = 0;
        for (cf32& c : hist) c = cf32(0.f, 0.f);
        for (float& f : dring) f = 0;
        for (float& f : sring) f = 0;
        for (float& f : pring) f = 0;
        for (uint32_t& r : reg) r = 0;
        grpOpen = false; jobs.clear(); inhibitUntil = 0;
        blkSum = 0; blkN = 0; blocks.clear(); nf = 0;
        lastGood = lastSync = -1e9; levelInit = false; lastPub = -1;
        std::lock_guard<std::mutex> lk(telMu);
        const P3iTelemetry old = t;
        P3iTelemetry z; z.inputRate = fs; z.blocksOk = old.blocksOk; z.blocksBad = old.blocksBad; z.syncs = old.syncs; z.maxRangeKm = old.maxRangeKm;
        z.refValid = refValid; z.refLat = refLat; z.refLon = refLon;
        t = z;
        for (auto& r : rec) { r.second.lastSeen = 0; r.second.lastTrack = -1e9; }
    }

    void onFrame(int64_t endN, bool inv) {
        uint8_t f[p3i::kAfterSync] = {};
        double pw = 0;
        for (int k = 0; k < kBits; k++) {
            const int64_t q = (endN + (int64_t)kSps * (k + 1)) & (kRing - 1);
            const float v = rawring[q] - mring[(endN) & (kRing - 1)];
            if ((v > 0) != inv) f[k >> 3] |= (uint8_t)(0x80 >> (k & 7));
        }
        const int64_t a = endN - 127, b = endN + (int64_t)kSps * kBits;
        for (int64_t i = a; i <= b; i++) pw += pring[i & (kRing - 1)];
        pw /= (double)(b - a + 1);
        const double tn = now();
        p3i::Packet p;
        std::lock_guard<std::mutex> lk(telMu);
        t.syncs++;
        lastSync = tn;
        if (!p3i::parseFrame(f, p)) { t.blocksBad++; return; }
        t.blocksOk++; lastGood = tn;
        const float lvl = nf > 0 ? (float)(10.0 * std::log10(std::max(pw, 1e-12) / nf)) : 0.f;
        levelEma = levelInit ? levelEma * 0.8f + lvl * 0.2f : lvl; levelInit = true;
        t.levelDb = lvl; t.snrDb = levelEma; t.dataValid = true;
        Rec& r = rec[p.icao];
        P3iAircraft& A = r.a;
        A.id = p.icao; A.acTypeRaw = p.acType; A.lat = p.lat; A.lon = p.lon; A.altM = p.altM;
        A.speedKt = (float)p.speedKt; A.trackDeg = (float)p.trackDeg; A.levelDb = lvl; A.packets++;
        r.lastSeen = tn;
        if (refValid) {
            const double d2r = M_PI / 180.0;
            const double dla = (p.lat - refLat) * d2r, dlo = (p.lon - refLon) * d2r;
            const double h = std::sin(dla / 2) * std::sin(dla / 2) + std::cos(refLat * d2r) * std::cos(p.lat * d2r) * std::sin(dlo / 2) * std::sin(dlo / 2);
            A.distKm = (float)(2 * 6371.0 * std::asin(std::min(1.0, std::sqrt(h)))); A.hasRange = true;
            double br = std::atan2(std::sin(dlo) * std::cos(p.lat * d2r), std::cos(refLat * d2r) * std::sin(p.lat * d2r) - std::sin(refLat * d2r) * std::cos(p.lat * d2r) * std::cos(dlo)) / d2r;
            if (br < 0) br += 360; A.bearingDeg = (float)br;
            t.maxRangeKm = std::max(t.maxRangeKm, A.distKm);
        }
        if (tn - r.lastTrack >= 3.0) {
            r.lastTrack = tn;
            A.track.push_back({(float)p.lat, (float)p.lon});
            if (A.track.size() > 120) A.track.erase(A.track.begin());
        }
    }

    void process(const cf32& x) {
        // low-pass (complex samples, real taps)
        hist[hpos] = x;
        cf32 acc(0.f, 0.f);
        int idx = hpos;
        for (int i = 0; i < kTaps; i++) { acc += hist[idx] * taps[i]; if (--idx < 0) idx = kTaps - 1; }
        if (++hpos >= kTaps) hpos = 0;
        const float pw = std::norm(acc);
        const cf32 z = acc * std::conj(prev);
        prev = acc;
        const float d = std::atan2(z.imag(), z.real());
        S += d - dring[n & (kSps - 1)];
        dring[n & (kSps - 1)] = d;
        // DC (carrier offset) from the last 32 bits, which the preamble and sync word keep balanced
        dsum += d - d256[n & 255];
        d256[n & 255] = d;
        const float off = dsum * (float)kSps / 256.f;
        const float v = S - off;
        rawring[n & (kRing - 1)] = S;
        mring[n & (kRing - 1)] = off;
        sring[n & (kRing - 1)] = v;
        pring[n & (kRing - 1)] = pw;
        blkSum += pw;
        if (++blkN >= kBlock) {
            blocks.push_back(blkSum / (double)blkN); blkSum = 0; blkN = 0;
            if (blocks.size() > 64) blocks.pop_front();
            nf = *std::min_element(blocks.begin(), blocks.end());
        }
        uint32_t& r = reg[n & (kSps - 1)];
        r = (r << 1) | (v > 0 ? 1u : 0u);
        if (n >= inhibitUntil && n > 64) {
            const int e0 = pop(r ^ kPat), e1 = pop(r ^ ~kPat);
            const int e = std::min(e0, e1);
            if (e <= 2) {
                float conf = 0;
                for (int k = 0; k < 32; k++) conf += std::fabs(sring[(n - (int64_t)kSps * k) & (kRing - 1)]);
                if (!grpOpen) { grpOpen = true; grpN0 = n; bestErr = 99; bestConf = 0; }
                if (e < bestErr || (e == bestErr && conf > bestConf)) { bestErr = e; bestConf = conf; bestN = n; bestInv = e1 < e0; }
            }
        }
        if (grpOpen && n >= grpN0 + kSps) {
            grpOpen = false;
            jobs.push_back({bestN, bestInv});
            inhibitUntil = bestN + (int64_t)kSps * kBits;
        }
        while (!jobs.empty() && n >= jobs.front().endN + (int64_t)kSps * kBits) {
            const Job j = jobs.front(); jobs.pop_front();
            onFrame(j.endN, j.inv);
        }
        n++;
    }

    void feed(const cf32* x, size_t cnt) {
        if (!isReady) return;
        std::lock_guard<std::mutex> lk(procMu);
        mixb.resize(cnt);
        const double w = -2.0 * M_PI * offHz / fs;
        for (size_t i = 0; i < cnt; i++) {
            mixb[i] = x[i] * cf32((float)std::cos(phase), (float)std::sin(phase));
            phase += w;
            if (phase > M_PI) phase -= 2 * M_PI; else if (phase < -M_PI) phase += 2 * M_PI;
        }
        if (rsPass) { for (const cf32& c : mixb) process(c); }
        else { ys.clear(); rs.process(mixb.data(), cnt, ys); for (const cf32& c : ys) process(c); }
        std::lock_guard<std::mutex> lt(telMu);
        t.timeSec = now();
    }

    std::string save() {
        std::lock_guard<std::mutex> lk(telMu);
        std::vector<P3iAircraft> v;
        for (auto& r : rec) v.push_back(r.second.a);
        return results::pack(v, t.blocksOk, t.blocksBad, t.maxRangeKm);
    }
    bool load(const std::string& blob) {
        std::vector<P3iAircraft> v; uint64_t ok = 0, bad = 0; float mr = 0;
        if (!results::unpack(blob, v, ok, bad, mr)) return false;
        std::lock_guard<std::mutex> lk(telMu);
        rec.clear();
        for (auto& a : v) { Rec& r = rec[a.id]; r.a = a; r.lastSeen = t.timeSec; r.lastTrack = -1e9; }
        t.blocksOk = ok; t.blocksBad = bad; t.maxRangeKm = mr;
        pubCount = ~0ull;
        return true;
    }

    bool telemetry(P3iTelemetry& out, uint64_t last) {
        std::lock_guard<std::mutex> lk(telMu);
        const double tn = t.timeSec;
        if (last == seq && seq && tn - lastPub < 1.0 && t.blocksOk + t.blocksBad == pubCount) return false;
        pubCount = t.blocksOk + t.blocksBad;
        for (auto it = rec.begin(); it != rec.end();) { if (tn - it->second.lastSeen > expirySec) it = rec.erase(it); else ++it; }
        P3iTelemetry o = t;
        o.noiseDb = nf > 0 ? (float)(10.0 * std::log10(nf)) : -120.f;
        o.state = (tn - lastGood < 5.0) ? 2 : (tn - lastSync < 5.0 ? 1 : 0);
        o.inputRate = fs;
        std::vector<std::pair<double, P3iAircraft>> v;
        for (auto& r : rec) { P3iAircraft a = r.second.a; a.ageSec = (float)(tn - r.second.lastSeen); v.push_back({r.second.lastSeen, std::move(a)}); }
        std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.first > b.first; });
        for (auto& p : v) o.aircraft.push_back(std::move(p.second));
        o.aircraftCount = (uint32_t)o.aircraft.size();
        o.refValid = refValid; o.refLat = refLat; o.refLon = refLon;
        o.seq = ++seq; lastPub = tn;
        out = std::move(o);
        return true;
    }
};

P3iReceiver::P3iReceiver() : p_(new Impl) {}
P3iReceiver::~P3iReceiver() = default;
void P3iReceiver::configure(double r) { std::lock_guard<std::mutex> lk(p_->procMu); p_->configure(r); }
void P3iReceiver::setSignalOffset(double hz) { std::lock_guard<std::mutex> lk(p_->procMu); p_->offHz = hz; }
void P3iReceiver::setReference(double la, double lo) { std::lock_guard<std::mutex> lk(p_->telMu); p_->refValid = true; p_->refLat = la; p_->refLon = lo; }
void P3iReceiver::clearReference() { std::lock_guard<std::mutex> lk(p_->telMu); p_->refValid = false; }
void P3iReceiver::setExpiry(double s) { std::lock_guard<std::mutex> lk(p_->telMu); p_->expirySec = s; }
bool P3iReceiver::ready() const { return p_->isReady; }
void P3iReceiver::reset() { std::lock_guard<std::mutex> lk(p_->procMu); p_->resetState(); }
void P3iReceiver::feed(const cf32* x, size_t n) { p_->feed(x, n); }
bool P3iReceiver::telemetry(P3iTelemetry& o, uint64_t s) { return p_->telemetry(o, s); }
std::string P3iReceiver::saveResults() const { return p_->save(); }
bool P3iReceiver::loadResults(const std::string& blob) { return p_->load(blob); }
void P3iReceiver::clearResults() { std::lock_guard<std::mutex> lk(p_->telMu); p_->rec.clear(); p_->t.blocksOk = p_->t.blocksBad = p_->t.syncs = 0; p_->t.maxRangeKm = 0; }
void P3iReceiver::setLogCallback(std::function<void(const std::string&)> cb) { p_->log = std::move(cb); }

ModeTuning p3iTuning() {
    ModeTuning t;
    t.stdMode = 911; t.id = "p3i"; t.name = "PilotAware P3i";
    t.minMhz = 860; t.maxMhz = 880; t.defMhz = 869.525;
    t.sampleRate = 1000000;
    t.basebandHz = 0;
    t.bandwidthMhz = 0.1;
    t.minSampleRate = 300000;
    t.tuneOffsetHz = 0;
    return t;
}

} // namespace dect2
