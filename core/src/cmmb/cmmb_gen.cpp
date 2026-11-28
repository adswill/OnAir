// CMMB test signal (see cmmb_gen.h).
//
// The transmitter model at 10 MHz, brought to the output rate with a root raised cosine filter, then
// an echo channel, a carrier offset, a clock offset and noise, scaled to the configured rms.
#include "dect2/cmmb/cmmb_gen.h"
#include "dect2/common/mathconst.h"
#include "dect2/common/stable_random.h"
#include "dect2/tv/demo_ts.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <random>

namespace dect2 {
namespace cmmb {

namespace {

constexpr int kHalf = 24;                 // the span of the filter on each side, in samples of 10 MHz
constexpr int kPhases = 2048;              // the resolution of the fractional delay
constexpr double kRollOff = 0.05;         // the roll-off of the root raised cosine
constexpr size_t kPool = 1u << 19;        // the noise pool
constexpr size_t kHist = 1u << 16;        // the history of the echo channel
constexpr double kNoiseBand = 8e6;        // the channel bandwidth the C/N is measured in

uint32_t xorshift(uint32_t& s) { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }

// The root raised cosine pulse at time t, in samples of the 10 MHz stream.
double rrcPulse(double t) {
    const double a = kRollOff, pi = dect2::math::kPi;
    if (std::fabs(t) < 1e-9) return 1.0 - a + 4.0 * a / pi;
    if (std::fabs(std::fabs(4.0 * a * t) - 1.0) < 1e-9)
        return a / std::sqrt(2.0) * ((1.0 + 2.0 / pi) * std::sin(pi / (4.0 * a)) + (1.0 - 2.0 / pi) * std::cos(pi / (4.0 * a)));
    return (std::sin(pi * t * (1.0 - a)) + 4.0 * a * t * std::cos(pi * t * (1.0 + a))) / (pi * t * (1.0 - (4.0 * a * t) * (4.0 * a * t)));
}

} // namespace

// ---------------------------------------------------------------------------------------------------
// The numbered test packets, the same layout as the ones of the DTMB mode: PID 0x100, packet n
// carries n and a pseudo random fill derived from n and the seed.
std::function<void(uint8_t*)> testPacketSource(uint32_t seed) {
    auto n = std::make_shared<uint32_t>(0);
    return [=](uint8_t* p) {
        const uint32_t k = (*n)++;
        p[0] = 0x47; p[1] = 0x01; p[2] = 0x00; p[3] = (uint8_t)(0x10 | (k & 15));
        p[4] = (uint8_t)(k >> 24); p[5] = (uint8_t)(k >> 16); p[6] = (uint8_t)(k >> 8); p[7] = (uint8_t)k;
        uint32_t s = (seed ^ (k * 0x9E3779B1u)) | 1u;
        for (int i = 8; i < 188; i++) p[i] = (uint8_t)(xorshift(s) >> 11);
    };
}

bool checkTestPacket(const uint8_t* p, uint32_t seed, uint32_t* number) {
    if (p[0] != 0x47 || p[1] != 0x01 || p[2] != 0x00) return false;
    const uint32_t k = ((uint32_t)p[4] << 24) | ((uint32_t)p[5] << 16) | ((uint32_t)p[6] << 8) | p[7];
    if (number) { if (*number != 0xFFFFFFFFu && *number != k) { *number = k; return false; } *number = k; }
    if (p[3] != (uint8_t)(0x10 | (k & 15))) return false;
    uint32_t s = (seed ^ (k * 0x9E3779B1u)) | 1u;
    for (int i = 8; i < 188; i++) if (p[i] != (uint8_t)(xorshift(s) >> 11)) return false;
    return true;
}

// ---------------------------------------------------------------------------------------------------
// The state of the test signal: the transmitter, the filter, the echo channel and the noise.
struct SignalState {
    SignalState(const SignalConfig& c, FrameTx::TsSource ts) : cfg(c), tx(c.tx, std::move(ts)) { init(); }

    void init();
    void ensure(long upTo);
    void generate(cf32* out, size_t n);

    SignalConfig cfg;
    FrameTx tx;
    // the 10 MHz stream and the position of the next output sample in it
    std::vector<float> re_, im_;
    long base_ = 0;                 // the index of re_[0] in the stream
    double tau_ = 0;                // the position of the next output sample, in samples of 10 MHz
    double step_ = 1;               // the samples of 10 MHz per output sample
    std::vector<float> table_;      // the pulse weights: the phases x the taps
    int phases_ = 0, taps_ = 0;
    std::vector<cf32> slot_;
    // the echo channel
    struct Path { double gain; long delay; };
    std::vector<Path> paths_;
    std::vector<cf32> hist_;
    size_t histPos_ = 0;
    // the carrier offset
    double dph_ = 0;
    cf32 rot_{1, 0}, cur_{1, 0};
    // the noise and the level
    std::vector<cf32> pool_;
    uint32_t rnd_ = 1;
    float noiseSigma_ = 0, gain_ = 1;
    double sigPower_ = 0;           // the power of the transmitter's output
    long produced_ = 0;
};

void SignalState::init() {
    phases_ = kPhases;
    taps_ = 2 * kHalf;
    table_.resize((size_t)phases_ * (size_t)taps_);
    for (int p = 0; p < phases_; p++) {
        const double f = (double)p / phases_;
        for (int k = 0; k < taps_; k++) table_[(size_t)p * (size_t)taps_ + (size_t)k] = (float)rrcPulse((kHalf - 1 - k) + f);
    }
    step_ = kSampleRate8M / cfg.rate * (1.0 + cfg.sroPpm * 1e-6);
    dph_ = 2.0 * dect2::math::kPi * cfg.cfoHz / cfg.rate;
    rot_ = cf32((float)std::cos(dph_), (float)std::sin(dph_));
    // the echoes: the delays are relative to the earliest path
    long mainDelay = 0;
    for (const auto& e : cfg.echoes) mainDelay = std::max(mainDelay, -(long)std::lround(e.delay));
    paths_.push_back({1.0, mainDelay});
    double power = 1.0;
    for (const auto& e : cfg.echoes) {
        const double g = std::pow(10.0, -e.attenuationDb / 20.0);
        paths_.push_back({g, mainDelay + (long)std::lround(e.delay)});
        power += g * g;
    }
    if (paths_.size() > 1) hist_.assign(kHist, cf32(0, 0));
    // the power of the transmitter's output: the first slot is measured and then used as the start of
    // the stream
    {
        const size_t n = (size_t)geometry().slotSamples;
        slot_.resize(n);
        tx.nextSlot(slot_.data());
        double p = 0.0;
        for (const cf32& v : slot_) p += (double)v.real() * v.real() + (double)v.imag() * v.imag();
        sigPower_ = p / (double)n;
        re_.reserve(n * 2);
        im_.reserve(n * 2);
        for (size_t i = 0; i < n; i++) { re_.push_back(slot_[i].real()); im_.push_back(slot_[i].imag()); }
    }
    // the noise: the C/N is measured in the 8 MHz channel, the noise is white over the whole output
    // band
    const double signalPower = sigPower_ * power;
    const double nPow = cfg.snrDb > 150 ? 0.0 : signalPower * std::pow(10.0, -cfg.snrDb / 10.0) * (cfg.rate / kNoiseBand);
    noiseSigma_ = (float)std::sqrt(nPow / 2.0);   // per component
    gain_ = (float)(cfg.rms / std::sqrt(signalPower + nPow));
    if (nPow > 0) {
        std::mt19937 rng(cfg.seed * 2654435761u + 17u);
        dect2::normal_distribution<float> nd(0.f, 1.f);
        pool_.resize(kPool);
        for (auto& v : pool_) v = cf32{nd(rng), nd(rng)};
    }
    rnd_ = cfg.seed * 747796405u + 2891336453u;
    if (!rnd_) rnd_ = 1;
}

void SignalState::ensure(long upTo) {
    const size_t n = (size_t)geometry().slotSamples;
    while (base_ + (long)re_.size() < upTo) {
        slot_.resize(n);
        tx.nextSlot(slot_.data());
        for (size_t i = 0; i < n; i++) { re_.push_back(slot_[i].real()); im_.push_back(slot_[i].imag()); }
    }
}

void SignalState::generate(cf32* out, size_t n) {
    for (size_t i = 0; i < n; i++) {
        const long i0 = (long)std::floor(tau_);
        ensure(i0 + kHalf + 1);
        const long first = i0 - kHalf + 1;
        // the filter: the pulse at the fractional phase, over the samples around the position
        float ar = 0.f, ai = 0.f;
        const int p = (int)std::lround((tau_ - (double)i0) * phases_);
        const float* w = &table_[(size_t)(p >= phases_ ? phases_ - 1 : p) * (size_t)taps_];
        const long off = first - base_;
        for (int k = 0; k < taps_; k++) {
            const long j = off + k;
            if (j < 0) continue;                    // before the start of the stream
            ar += w[k] * re_[(size_t)j];
            ai += w[k] * im_[(size_t)j];
        }
        cf32 v(ar, ai);
        if (!hist_.empty()) {
            hist_[histPos_ & (kHist - 1)] = v;
            cf32 acc(0, 0);
            for (const Path& pa : paths_) acc += (float)pa.gain * hist_[(histPos_ - (size_t)pa.delay) & (kHist - 1)];
            histPos_++;
            v = acc;
        }
        // the carrier offset
        v *= cur_;
        cur_ *= rot_;
        if ((++produced_ & 4095) == 0) cur_ /= std::abs(cur_);
        out[i] = v;
        tau_ += step_;
    }
    // the noise, in chunks so that the pool is not walked in step with the signal
    if (noiseSigma_ > 0) {
        size_t i = 0;
        while (i < n) {
            const size_t len = std::min<size_t>(512, n - i);
            const uint32_t r = xorshift(rnd_);
            const size_t start = r & (kPool - 1);
            const float sgn = (r >> 31) ? -1.f : 1.f;
            for (size_t k = 0; k < len; k++) out[i + k] += noiseSigma_ * sgn * pool_[(start + k) & (kPool - 1)];
            i += len;
        }
    }
    for (size_t i = 0; i < n; i++) {
        float re = out[i].real() * gain_, im = out[i].imag() * gain_;
        re = std::max(-0.89f, std::min(0.89f, re));
        im = std::max(-0.89f, std::min(0.89f, im));
        out[i] = cf32(re, im);
    }
    // drop the samples that are no longer needed
    const long keep = (long)std::floor(tau_) - kHalf - 2;
    if (keep - base_ > 65536) {
        const size_t d = (size_t)(keep - base_);
        re_.erase(re_.begin(), re_.begin() + (long)d);
        im_.erase(im_.begin(), im_.begin() + (long)d);
        base_ += (long)d;
    }
}

// ---------------------------------------------------------------------------------------------------
// The test signal

Signal::Signal(const SignalConfig& cfg, FrameTx::TsSource ts)
    : cfg_(cfg), state_(std::make_shared<SignalState>(cfg, std::move(ts))) {}

void Signal::generate(cf32* out, size_t n) {
    state_->generate(out, n);
}

} // namespace cmmb

namespace {

class CmmbSynth : public ModeSynth {
public:
    CmmbSynth(const cmmb::SignalConfig& c, cmmb::FrameTx::TsSource ts, double rate) : sig_(c, std::move(ts)), rate_(rate) {}
    double sampleRate() const override { return rate_; }
    void generate(cf32* out, size_t n) override { sig_.generate(out, n); }
private:
    cmmb::Signal sig_;
    double rate_;
};

// The transport stream bit rate of a configuration: the payload of Annex E, 40 slots per second.
double netBitrate(const cmmb::TxConfig& tx) {
    for (const auto& p : cmmb::payloadTable())
        if (p.mod == tx.mod && p.rate == tx.rate && p.rs == tx.rs) return p.kbpsPerSlot * 40.0 * 1000.0;
    return 5e6;
}

std::unique_ptr<ModeSynth> makeCmmbSynthImpl(const SynthConfig& cfg, double sampleRate, cmmb::FrameTx::TsSource tsIn) {
    using namespace cmmb;
    if (sampleRate < 8e6) return nullptr;          // the channel is 8 MHz wide
    SignalConfig sc;
    sc.rate = sampleRate;
    sc.snrDb = cfg.snrDb;
    sc.cfoHz = cfg.cfoHz;
    sc.sroPpm = cfg.sroPpm;
    static const Modulation mods[3] = {Modulation::Bpsk, Modulation::Qpsk, Modulation::Qam16};
    static const LdpcRate rates[2] = {LdpcRate::Half, LdpcRate::ThreeQuarters};
    static const RsCode rss[4] = {RsCode::R240, RsCode::R224, RsCode::R192, RsCode::R176};
    sc.tx.mod = mods[std::max(0, std::min(2, cfg.modeOpt[0]))];
    sc.tx.rate = rates[std::max(0, std::min(1, cfg.modeOpt[1]))];
    sc.tx.rs = rss[std::max(0, std::min(3, cfg.modeOpt[2]))];
    sc.tx.scramblerOption = std::max(0, std::min(kScramblerOptions - 1, cfg.modeOpt[3]));
    sc.tx.txIdIndex = std::max(0, std::min(255, cfg.modeOpt[5]));
    if (cfg.echoDb > 0) sc.echoes.push_back({cfg.echoDb, (double)cfg.echoDelay});
    if (cfg.modeVal[0] > 0) sc.echoes.push_back({cfg.modeVal[0], cfg.modeVal[1]});
    FrameTx::TsSource ts = tsIn ? std::move(tsIn)
                                : (cfg.modeOpt[4] == 1 ? testPacketSource(1) : demoTsSource(netBitrate(sc.tx)));
    return std::make_unique<CmmbSynth>(sc, std::move(ts), sampleRate);
}

} // namespace

std::unique_ptr<ModeSynth> makeCmmbSynth(const SynthConfig& cfg, double sampleRate) {
    return makeCmmbSynthImpl(cfg, sampleRate, {});
}

std::unique_ptr<ModeSynth> makeCmmbSynth(const SynthConfig& cfg, double sampleRate, std::function<void(uint8_t*)> ts) {
    return makeCmmbSynthImpl(cfg, sampleRate, std::move(ts));
}

} // namespace dect2
