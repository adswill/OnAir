// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// MOBITEX receiver and test signal (see mobitex_rcv.h). The frame format and the hunter are in mobitex_rx.h.
#include "dect2/mobitex/mobitex_rcv.h"
#include "dect2/mobitex/mobitex_fec.h"
#include "dect2/mobitex/mobitex_rx.h"
#include "dect2/mobitex/mobitex_tel.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <mutex>
#include <random>
#include <string>
#include <vector>

namespace dect2 {

namespace {
constexpr double kBaud = 8000.0;
constexpr int kSps = 8;                       // samples per symbol after the decimation
constexpr double kFs = kBaud * kSps;          // 64 kHz
constexpr double kDev = 2000.0;               // deviation of the test signal: +-2 kHz (modulation index 0.5)
double nowUtc() { return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count(); }

std::string hexOf(const std::vector<uint8_t>& d) {
    std::string s;
    char b[4];
    for (uint8_t v : d) { snprintf(b, sizeof b, "%02X ", v); s += b; }
    return s;
}
std::string asciiOf(const std::vector<uint8_t>& d) {
    std::string s;
    for (uint8_t v : d) s += (v >= 0x20 && v < 0x7F) ? (char)v : '.';
    return s;
}
} // namespace

struct MobitexReceiver::Impl {
    std::mutex mu;
    std::function<void(const std::string&)> log;
    double rate = 0, offsetHz = 0;
    MobitexTelemetry pub;
    std::atomic<bool> resetReq{true}, offsetReq{false}, clearReq{false};
    double curRate = 0;
    bool running = false;
    // front end: mix by -offset, average down to kFs
    std::complex<double> rot{1, 0}, rotStep{1, 0};
    double step = 0, left = 0;
    std::complex<float> acc{0, 0};
    // discriminator: the phase step of each sample, summed over one symbol
    std::complex<float> prev{1, 0};
    std::array<float, kSps> ring{};
    int ringPos = 0;
    float sum = 0;
    int64_t nOut = 0;
    int64_t nIn = 0;
    double nextReport = 0;
    double secPow = 0; int secN = 0;
    std::vector<float> levelHist;
    double t0 = 0;
    std::vector<std::unique_ptr<mobitex::MobitexRx>> hunters;   // one per symbol phase
    std::vector<MobitexFrameRow> frames;
    uint64_t okTotal = 0, badTotal = 0;
    std::vector<uint16_t> learned;
    bool changed = true;

    void resetState() {
        double off;
        std::function<void(const std::string&)> cb;
        { std::lock_guard<std::mutex> lk(mu); curRate = rate; off = offsetHz; cb = log; }
        running = curRate >= mobitexTuning().minSampleRate - 1;
        if (running) { step = curRate / kFs; left = step; setOffset(off); }
        acc = {0, 0};
        prev = {1, 0};
        ring.fill(0);
        ringPos = 0; sum = 0;
        nOut = 0; nIn = 0; nextReport = 0; secPow = 0; secN = 0;
        levelHist.clear();
        hunters.clear();
        for (int q = 0; q < kSps; q++)
            hunters.push_back(std::make_unique<mobitex::MobitexRx>([this](const mobitex::MobitexFrame& f) { onFrame(f); }));
        frames.clear(); okTotal = 0; badTotal = 0; learned.clear();
        t0 = nowUtc();
        { std::lock_guard<std::mutex> lk(mu); pub.inputRate = curRate; }
        changed = true;
        if (cb && curRate > 0) cb(running ? "MOBITEX: 8 kbit/s GMSK, frames and blocks with CRC" : "MOBITEX: the sample rate is too low (250 kHz or more)");
    }
    void setOffset(double hz) {
        const double w = -2.0 * M_PI * hz / curRate;
        rotStep = std::polar(1.0, w);
    }
    void process(std::complex<float> v) {
        secPow += (double)std::norm(v); secN++;
        if (secN >= (int)kFs) {
            levelHist.push_back((float)(10 * std::log10(secPow / secN + 1e-12)));
            if (levelHist.size() > kMobitexHist) levelHist.erase(levelHist.begin());
            secPow = 0; secN = 0; changed = true;
        }
        const std::complex<float> d = v * std::conj(prev);
        prev = v;
        sum += std::arg(d) - ring[(size_t)ringPos];
        ring[(size_t)ringPos] = std::arg(d);
        ringPos = (ringPos + 1) % kSps;
        if (hunters.size() == (size_t)kSps) hunters[(size_t)(nOut % kSps)]->pushBit(sum > 0 ? 1 : 0);
        nOut++;
    }
    void onFrame(const mobitex::MobitexFrame& f) {
        const double now = (double)nOut / kFs;
        MobitexFrameRow r;
        r.utc = (int64_t)(t0 + now); r.timeSec = now;
        r.sync = f.sync; r.base = f.base; r.blocks = f.blocks; r.crcOk = f.crcOk;
        r.hex = hexOf(f.data); r.ascii = asciiOf(f.data);
        std::lock_guard<std::mutex> lk(mu);
        frames.insert(frames.begin(), r);
        if (frames.size() > kMobitexFramesMax) frames.pop_back();
        okTotal += (uint64_t)f.crcOk;
        badTotal += (uint64_t)(f.blocks - f.crcOk);
        // a sync word learned by one hunter is known to all of them
        for (const auto& h : hunters)
            for (uint16_t s : h->syncs())
                if (std::find(learned.begin(), learned.end(), s) == learned.end()) learned.push_back(s);
        for (const auto& h : hunters) for (uint16_t s : learned) h->addSync(s);
        changed = true;
    }
    void report() {
        std::lock_guard<std::mutex> lk(mu);
        if (!changed && pub.seq > 0) return;
        MobitexTelemetry& p = pub;
        p.seq++;
        p.timeSec = (double)nOut / kFs;
        p.inputRate = curRate;
        p.levelDb = levelHist.empty() ? -200.f : levelHist.back();
        p.levelHist = levelHist;
        p.frames = frames; p.learned = learned;
        p.blocksOk = okTotal; p.blocksBad = badTotal;
        p.state = okTotal ? 1 : 0;
        p.dataValid = okTotal > 0;
        changed = false;
    }
};

MobitexReceiver::MobitexReceiver() : p_(std::make_unique<Impl>()) {}
MobitexReceiver::~MobitexReceiver() = default;

void MobitexReceiver::configure(double r) { std::lock_guard<std::mutex> lk(p_->mu); p_->rate = r; p_->resetReq = true; }
void MobitexReceiver::setSignalOffset(double hz) { std::lock_guard<std::mutex> lk(p_->mu); p_->offsetHz = hz; p_->offsetReq = true; }
bool MobitexReceiver::ready() const { std::lock_guard<std::mutex> lk(p_->mu); return p_->rate >= mobitexTuning().minSampleRate - 1; }
void MobitexReceiver::reset() { p_->resetReq = true; }

void MobitexReceiver::feed(const cf32* x, size_t n) {
    Impl& m = *p_;
    if (m.resetReq.exchange(false)) { m.offsetReq = false; m.resetState(); }
    if (m.offsetReq.exchange(false) && m.running) { double o; { std::lock_guard<std::mutex> lk(m.mu); o = m.offsetHz; } m.setOffset(o); }
    if (m.clearReq.exchange(false)) { m.frames.clear(); m.okTotal = 0; m.badTotal = 0; m.changed = true; }
    if (m.curRate <= 0) return;
    m.nIn += (int64_t)n;
    if (m.running) {
        for (size_t i = 0; i < n; i++) {
            std::complex<float> v(x[i].real(), x[i].imag());
            if (!std::isfinite(v.real()) || !std::isfinite(v.imag())) v = {0, 0};
            v *= std::complex<float>((float)m.rot.real(), (float)m.rot.imag());
            m.rot *= m.rotStep;
            if ((i & 1023) == 0) m.rot /= std::abs(m.rot);
            if (m.left > 1.0) { m.acc += v; m.left -= 1.0; }
            else {
                m.acc += v * (float)m.left;
                m.process(m.acc / (float)m.step);
                m.acc = v * (float)(1.0 - m.left);
                m.left = m.step - (1.0 - m.left);
            }
        }
    }
    while ((double)m.nIn >= m.nextReport) { m.nextReport += 0.25 * m.curRate; m.report(); }
}

bool MobitexReceiver::telemetry(MobitexTelemetry& out, uint64_t lastSeq) {
    std::lock_guard<std::mutex> lk(p_->mu);
    if (p_->pub.seq <= lastSeq) return false;
    out = p_->pub;
    return true;
}
void MobitexReceiver::setLogCallback(std::function<void(const std::string&)> cb) { std::lock_guard<std::mutex> lk(p_->mu); p_->log = std::move(cb); }
void MobitexReceiver::clearResults() {
    p_->clearReq = true;
    std::lock_guard<std::mutex> lk(p_->mu);
    p_->pub.frames.clear(); p_->pub.blocksOk = 0; p_->pub.state = 0; p_->pub.seq++;
}

ModeTuning mobitexTuning() {
    ModeTuning t;
    t.stdMode = 912;
    t.id = "mobitex";
    t.name = "MOBITEX";
    t.minMhz = 380; t.maxMhz = 960; t.defMhz = 437.0;   // the network's channels are set in the tuning bar (437 MHz is only a start)
    t.sampleRate = 2000000;
    t.basebandHz = 1750000;
    t.bandwidthMhz = 0.0125;                             // 12.5 kHz channels
    t.minSampleRate = 250000;
    t.tuneOffsetHz = 20000;
    return t;
}

// ---------------------------------------------------------------- test signal
namespace {
constexpr uint16_t kTestSync = 0xA5C3;
constexpr uint8_t kTestBase = 42, kTestControl = 3;

void pushBits(std::vector<uint8_t>& out, uint32_t v, int n) {
    for (int k = n - 1; k >= 0; k--) out.push_back((uint8_t)((v >> k) & 1));
}

// the bits of one frame as the hunter reads them (mobitex_rx.h): preamble, sync, three Hamming words of header, blocks
// (18 data bytes and CRC-16 each, Hamming(12,8) per byte pair, block-interleaved)
std::vector<uint8_t> frameBits(uint8_t base, uint8_t control, const std::vector<std::vector<uint8_t>>& blocks) {
    std::vector<uint8_t> bits;
    for (int i = 0; i < 16; i++) bits.push_back((uint8_t)(i & 1));
    pushBits(bits, kTestSync, 16);
    for (uint32_t w : {(uint32_t)mobitex::encode12(base), (uint32_t)mobitex::encode12(control), (uint32_t)mobitex::encode12((uint8_t)blocks.size())})
        pushBits(bits, w, 12);
    for (const auto& blk : blocks) {
        std::vector<uint8_t> d(blk);
        d.resize(18, 0);
        const uint16_t crc = mobitex::crc16X25(d.data(), 18);
        d.push_back((uint8_t)(crc >> 8));
        d.push_back((uint8_t)crc);
        std::vector<uint8_t> y;                       // 240 coded bits: ten byte pairs, three bytes each
        for (size_t i = 0; i < 20; i += 2) {
            const int w0 = mobitex::encode12(d[i]), w1 = mobitex::encode12(d[i + 1]);
            pushBits(y, (uint32_t)(w0 >> 4), 8);
            pushBits(y, (uint32_t)(((w0 & 0xF) << 4) | (w1 >> 8)), 8);
            pushBits(y, (uint32_t)(w1 & 0xFF), 8);
        }
        const size_t at = bits.size();
        bits.resize(at + 240);
        for (int i = 0; i < 240; i++) bits[at + (size_t)mobitex::interleaveIndex(i)] = y[(size_t)i];
    }
    return bits;
}

std::vector<uint8_t> bytesOf(const char* s) { return std::vector<uint8_t>(s, s + std::char_traits<char>::length(s)); }

class MobitexSynth : public ModeSynth {
public:
    MobitexSynth(const SynthConfig& s, double rate) : rate_(rate), rng_(11) {
        const std::vector<uint8_t> bits = frameBits(kTestBase, kTestControl, {bytesOf("OnAir SDR test frame 1"), bytesOf("OnAir SDR test frame 2")});
        double ph = 0;
        for (uint8_t b : bits)
            for (int k = 0; k < kSps; k++) {
                ph += 2.0 * M_PI * (b ? kDev : -kDev) / kFs;
                sig_.emplace_back((float)(0.22 * std::cos(ph)), (float)(0.22 * std::sin(ph)));
            }
        cycle_ = (size_t)(kFs * 2.0);
        while (sig_.size() < cycle_) sig_.emplace_back((float)(0.22 * std::cos(ph)), (float)(0.22 * std::sin(ph)));   // carrier between frames
        if (sig_.size() > cycle_) cycle_ = sig_.size();
        const double snr = std::pow(10.0, s.snrDb / 10.0);
        const double pSig = 0.22 * 0.22;
        noiseSigma_ = std::sqrt(pSig / snr * (rate_ / kBaud) / 2.0);
        if (s.snrDb >= 99) noiseSigma_ = 0;
        step_ = kFs / rate_;
        rotStep_ = std::polar(1.0, -2.0 * M_PI * 20000.0 / rate_);   // the radio sits 20 kHz above the dial
    }
    double sampleRate() const override { return rate_; }
    void generate(cf32* out, size_t n) override {
        std::normal_distribution<float> g(0.f, 1.f);
        for (size_t i = 0; i < n; i++) {
            const size_t k = (size_t)pos_;
            const float f = (float)(pos_ - (double)k);
            const std::complex<float> a = sig_[k % cycle_], c = sig_[(k + 1) % cycle_];
            std::complex<float> v = a * (1.f - f) + c * f;
            v *= std::complex<float>((float)rot_.real(), (float)rot_.imag());
            rot_ *= rotStep_;
            if ((i & 1023) == 0) rot_ /= std::abs(rot_);
            if (noiseSigma_ > 0) v += std::complex<float>(g(rng_), g(rng_)) * (float)noiseSigma_;
            out[i] = cf32(v.real(), v.imag());
            pos_ += step_;
            if (pos_ >= (double)cycle_) pos_ -= (double)cycle_;
        }
    }
private:
    double rate_;
    std::mt19937 rng_;
    std::vector<std::complex<float>> sig_;
    size_t cycle_ = 0;
    double noiseSigma_ = 0, step_ = 1, pos_ = 0;
    std::complex<double> rot_{1, 0}, rotStep_{1, 0};
};
} // namespace

std::unique_ptr<ModeSynth> makeMobitexSynth(const SynthConfig& cfg, double sampleRate) {
    if (sampleRate <= 0) return nullptr;
    return std::make_unique<MobitexSynth>(cfg, sampleRate);
}

} // namespace dect2
