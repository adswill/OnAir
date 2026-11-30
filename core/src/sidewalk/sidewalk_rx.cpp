// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Sidewalk receiver and test signal (see sidewalk_rx.h).
#include "dect2/sidewalk/sidewalk_rx.h"
#include "dect2/sidewalk/sidewalk.h"
#include "dect2/sidewalk/sidewalk_tel.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <complex>
#include <mutex>
#include <random>
#include <vector>

namespace dect2 {
namespace {
using cfs = std::complex<float>;
constexpr double kChRate = 200000.0;
double nowUtc() { return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count(); }
}

struct SidewalkReceiver::Impl {
    std::mutex mu;
    std::function<void(const std::string&)> log;
    double rate = 0, centre = 0;
    SidewalkTelemetry pub;
    std::atomic<bool> resetReq{true}, clearReq{false};
    double curRate = 0, curCentre = 0;
    bool running = false;
    std::vector<cfs> buf;
    int64_t bufStart = 0, nIn = 0;     // absolute index of buf[0]
    double nextProc = 0;
    std::vector<double> offs; std::vector<int> ids; std::vector<uint32_t> per;
    struct Seen { int ch; std::vector<uint8_t> psdu; int64_t at; };
    std::vector<Seen> seen;
    std::vector<SidewalkPacketRow> packets; std::vector<SidewalkEvent> events;
    std::vector<float> levelHist;
    uint64_t okTotal = 0; double t0 = 0; bool changed = true;
    double secPow = 0; int64_t secN = 0;

    void resetState() {
        { std::lock_guard<std::mutex> lk(mu); curRate = rate; curCentre = centre; }
        const double r = curRate;
        running = r >= 2 * kChRate - 1 && std::fabs(r / kChRate - std::round(r / kChRate)) < 1e-6;
        offs.clear(); ids.clear();
        if (running) {
            const double half = r * 0.45;
            if (curCentre > 0) { for (int c = 0; c < sidewalk::kGridChannels; c++) { const double o = sidewalk::channelHz(c) - curCentre; if (std::fabs(o) <= half) { offs.push_back(o); ids.push_back(c); } } }
            else for (int k = -(int)(half / kChRate); k <= (int)(half / kChRate); k++) { offs.push_back(k * kChRate); ids.push_back(-1); }
        }
        per.assign(offs.size(), 0); buf.clear(); bufStart = 0; nIn = 0; nextProc = 0.35 * r; seen.clear(); secPow = 0; secN = 0;
        t0 = nowUtc(); changed = true;
        std::function<void(const std::string&)> cb; { std::lock_guard<std::mutex> lk(mu); cb = log; }
        if (cb && r > 0) cb(running ? "Sidewalk: 50 kbit/s GFSK frames on the 200 kHz channels in the capture" : "Sidewalk: the sample rate must be a multiple of 200 kHz, 400 kHz or more");
    }
    void addEvent(const std::string& s, double sec) { SidewalkEvent e; e.utc = (int64_t)(t0 + sec); e.timeSec = sec; e.text = s; events.insert(events.begin(), e); if (events.size() > kSidewalkEventsMax) events.pop_back(); }
    void process() {
        const double r = curRate;
        std::lock_guard<std::mutex> lk(mu);
        for (size_t c = 0; c < offs.size(); c++) {
            const auto ch = sidewalk::channelize(buf, r, offs[c], kChRate);
            for (const auto& f : sidewalk::demodulate(ch, kChRate)) {
                const int64_t at = bufStart + (int64_t)(f.sample * (r / kChRate));
                bool dup = false;
                for (const Seen& s : seen) if (s.ch == (int)c && s.psdu == f.phy.psdu && std::llabs(s.at - at) < (int64_t)(0.02 * r)) { dup = true; break; }
                if (dup) continue;
                seen.push_back({(int)c, f.phy.psdu, at});
                SidewalkPacketRow row; const double now = (double)at / r;
                row.utc = (int64_t)(t0 + now); row.timeSec = now; row.channel = ids[c]; row.chanMhz = (curCentre > 0 ? curCentre + offs[c] : offs[c]) / 1e6;
                row.cfoHz = f.cfoHz; row.crcVariant = f.crcVariant;
                double pw = 0; const size_t n0 = f.sample, n1 = std::min(ch.size(), n0 + (size_t)(f.phy.psdu.size() + 16) * 32);
                for (size_t i = n0; i < n1; i++) pw += std::norm(ch[i]);
                row.rssiDb = (float)(10 * std::log10(pw / std::max<size_t>(1, n1 - n0) + 1e-12));
                const sidewalk::MacInfo& m = f.mac;
                row.beacon = m.isBeacon; row.kind = m.ok ? (m.isBeacon ? "beacon" : m.type == sidewalk::kAck ? "ack" : m.type == sidewalk::kNetData ? "network data" : "data") : "frame";
                if (m.ok) { row.gwId = m.gwId; row.panId = m.panId; row.hopSeed = m.hopSeed; row.hopSeq = m.hopSeq;
                    if (!m.isBeacon) { row.hasAddr = true; row.src = m.src; row.dst = m.dst; row.srcFmt = m.srcFmt; row.dstFmt = m.dstFmt; row.seqNum = m.seqNum; row.payloadLen = (int)m.payloadLen; } }
                packets.insert(packets.begin(), row); if (packets.size() > kSidewalkPacketsMax) packets.pop_back();
                per[c]++; okTotal++;
                addEvent(sidewalk::describe(m) + (row.channel >= 0 ? " on channel " + std::to_string(row.channel) : ""), now);
                changed = true;
            }
        }
        seen.erase(std::remove_if(seen.begin(), seen.end(), [&](const Seen& s) { return (double)(nIn - s.at) > 1.0 * r; }), seen.end());
    }
    void report() {
        std::lock_guard<std::mutex> lk(mu);
        if (!changed && pub.seq > 0) return;
        SidewalkTelemetry& p = pub;
        p.seq++; p.timeSec = curRate > 0 ? (double)nIn / curRate : 0; p.inputRate = curRate;
        p.levelDb = levelHist.empty() ? -200.f : levelHist.back(); p.levelHist = levelHist;
        p.packets = packets; p.events = events; p.blocksOk = okTotal; p.state = okTotal ? 1 : 0; p.dataValid = okTotal > 0;
        p.channelsListened = (int)offs.size(); p.perChannel = per; p.channelIds = ids;
        changed = false;
    }
};

SidewalkReceiver::SidewalkReceiver() : p_(std::make_unique<Impl>()) {}
SidewalkReceiver::~SidewalkReceiver() = default;
void SidewalkReceiver::configure(double r) { std::lock_guard<std::mutex> lk(p_->mu); p_->rate = r; p_->resetReq = true; }
void SidewalkReceiver::setSignalOffset(double) {}
void SidewalkReceiver::setCentreHz(double hz) { std::lock_guard<std::mutex> lk(p_->mu); p_->centre = hz; p_->resetReq = true; }
bool SidewalkReceiver::ready() const { std::lock_guard<std::mutex> lk(p_->mu); return p_->rate >= 2 * kChRate - 1; }
void SidewalkReceiver::reset() { p_->resetReq = true; }

void SidewalkReceiver::feed(const cf32* x, size_t n) {
    Impl& m = *p_;
    if (m.resetReq.exchange(false)) m.resetState();
    if (m.clearReq.exchange(false)) { m.packets.clear(); m.events.clear(); m.okTotal = 0; std::fill(m.per.begin(), m.per.end(), 0); m.seen.clear(); m.changed = true; }
    if (m.curRate <= 0) return;
    if (m.running) {
        for (size_t i = 0; i < n; i++) {
            cfs v(x[i].real(), x[i].imag());
            if (!std::isfinite(v.real()) || !std::isfinite(v.imag())) v = {0, 0};
            m.buf.push_back(v); m.secPow += std::norm(v); m.secN++;
            if (m.secN >= (int64_t)m.curRate) { m.levelHist.push_back((float)(10 * std::log10(m.secPow / m.secN + 1e-12))); if (m.levelHist.size() > kSidewalkHist) m.levelHist.erase(m.levelHist.begin()); m.secPow = 0; m.secN = 0; m.changed = true; }
        }
        m.nIn += (int64_t)n;
        if ((double)m.nIn >= m.nextProc) {
            m.process();
            const size_t keep = (size_t)(0.1 * m.curRate);   // a frame is at most 55 ms
            if (m.buf.size() > keep) { m.bufStart += (int64_t)(m.buf.size() - keep); m.buf.erase(m.buf.begin(), m.buf.end() - keep); }
            m.nextProc = (double)m.nIn + 0.25 * m.curRate;
        }
    } else m.nIn += (int64_t)n;
    if (m.nIn % 4 == 0 || m.changed) m.report();
}

bool SidewalkReceiver::telemetry(SidewalkTelemetry& out, uint64_t lastSeq) { std::lock_guard<std::mutex> lk(p_->mu); if (p_->pub.seq <= lastSeq) return false; out = p_->pub; return true; }
void SidewalkReceiver::setLogCallback(std::function<void(const std::string&)> cb) { std::lock_guard<std::mutex> lk(p_->mu); p_->log = std::move(cb); }
void SidewalkReceiver::clearResults() {
    p_->clearReq = true;
    std::lock_guard<std::mutex> lk(p_->mu);
    p_->pub.events.clear(); p_->pub.packets.clear(); p_->pub.blocksOk = 0; p_->pub.state = 0; p_->pub.seq++;
}

ModeTuning sidewalkTuning() {
    ModeTuning t;
    t.stdMode = 907;
    t.id = "sidewalk";
    t.name = "Amazon Sidewalk";
    t.minMhz = 902.2; t.maxMhz = 927.8; t.defMhz = 915.0;
    t.sampleRate = 2000000;
    t.basebandHz = 1750000;
    t.bandwidthMhz = 1.8;
    t.minSampleRate = 400000;
    t.tuneOffsetHz = 0;
    return t;
}

namespace {
class SidewalkSynth : public ModeSynth {
public:
    SidewalkSynth(const SynthConfig& s, double rate) : rate_(std::round(rate / kChRate) * kChRate), rng_(11) {
        cycle_ = (size_t)rate_;   // 1 s
        sig_.assign(cycle_, cfs(0, 0));
        const int nb = 69; const uint32_t seed = 0x1234ABCD;
        for (int k = 0; k < 2; k++) {   // beacon on its hop channel, then a data frame on another
            const std::vector<uint8_t> psdu = k == 0 ? sidewalk::buildBeacon(0x1122334455ull, 0x0A0B0C0D0Eull, seed, 100)
                                                    : sidewalk::buildMessage(sidewalk::kData, 0x0112233445ull, 0, 7, std::vector<uint8_t>(40, 0x5A));
            sidewalk::PhyFrame f; f.psdu = psdu;
            const int gch = (k == 0 ? sidewalk::beaconChannel(seed, 100, nb) : sidewalk::beaconChannel(seed, 101, nb)) % 9 - 4;   // inside +-4 channels of the centre
            const auto iq = sidewalk::modulate(sidewalk::encodePhy(f), rate_, gch * kChRate + s.cfoHz);
            const size_t at = (size_t)(rate_ * (0.15 + 0.45 * k));
            for (size_t i = 0; i < iq.size() && at + i < cycle_; i++) sig_[at + i] += iq[i] * 0.3f;
        }
        const double snr = std::pow(10.0, s.snrDb / 10.0), ps = 0.3 * 0.3;
        noise_ = s.snrDb >= 99 ? 0 : std::sqrt(ps / snr * (rate_ / kChRate) / 2.0);
    }
    double sampleRate() const override { return rate_; }
    void generate(cf32* out, size_t n) override {
        std::normal_distribution<float> g(0.f, 1.f);
        for (size_t i = 0; i < n; i++) {
            cfs v = sig_[pos_]; if (++pos_ >= cycle_) pos_ = 0;
            if (noise_ > 0) v += cfs(g(rng_), g(rng_)) * (float)noise_;
            out[i] = cf32(v.real(), v.imag());
        }
    }
private:
    double rate_; std::mt19937 rng_; std::vector<cfs> sig_; size_t cycle_ = 0, pos_ = 0; double noise_ = 0;
};
} // namespace

std::unique_ptr<ModeSynth> makeSidewalkSynth(const SynthConfig& cfg, double sampleRate) {
    if (sampleRate < 2 * kChRate) return nullptr;
    return std::make_unique<SidewalkSynth>(cfg, sampleRate);
}

} // namespace dect2
