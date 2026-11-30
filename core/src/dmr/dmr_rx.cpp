// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// DMR receiver: front end (decimation, DC removal, carrier offset correction, channel filter, discriminator, matched filter) and the glue to the link layer.
#include "dect2/dmr/dmr_rx.h"
#include "dect2/dmr/dmr_slot_sync.h"
#include "dect2/dsp/up6.h"
#include "dect2/results/results_io.h"
#include "dect2/dmr/dmr_dsp.h"
#include "dect2/dmr/dmr_ambe.h"
#include "dect2/audio/audioout.h"
#include "dect2/voice/voice_monitor.h"
#include "dect2/dsp/exact_resampler.h"
#include "dect2/dsp/fftutil.h"
#include "dmr_link.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <complex>
#include <cstring>
#include <mutex>
#include <vector>
#include "dect2/dsp/adaptive_chan.h"

namespace dect2 {

using namespace dmr;

namespace {

constexpr double kChanPass = 5400.0, kChanStop = 9500.0;   // channel filter after the carrier offset correction
constexpr double kChanHalfWidthHz = 5100.0;                 // half width of the DMR signal: kChanPass less the margin, so an offset of 0 gives kChanPass
constexpr int kSpecN = 1024;
// Coarse carrier search while nothing decodes: the power spectrum before the oscillator, 8 frames (0.17 s) summed, a window of +-2.5 kHz slid over
// +-18 kHz. A radio that is 50 ppm off at 446 MHz is 22 kHz away; the sync tracking alone follows about 6 kHz. An error beyond kCoarseHz is mixed out
// at the input rate, ahead of the decimation (which passes +-22 kHz), so that a carrier near the edge is brought into the middle; a smaller one by
// the oscillator at 48 kHz, after the DC removal, so that the radio's DC spike is not moved into the channel.
constexpr int kAfcFrames = 8;
// Fast start (3.5): a cold receiver does not wait for the whole sum. After kAfcFastFrames frames (64 ms) a carrier at least kAfcFastRatio times the noise
// is accepted at once (an offset of 7 kHz or more would otherwise cost the first 0.2 s of a short call); weaker ones still wait for the full sum.
constexpr int kAfcFastFrames = 3;
constexpr double kAfcFastRatio = 20.0;
constexpr double kCoarseHz = 7000.0;
constexpr double kAfcRange = 18000.0, kAfcHalfWidth = 2500.0, kAfcMinStep = 1500.0, kAfcMinRatio = 4.0;
constexpr int kPublishSamples = 12000;                      // 0.25 s at 48 kHz

// Pick the integer decimation to a rate just above 48 kHz: a factor with small prime factors keeps the filters short, and the exact
// resampler takes care of what is left.
int pickDecimation(double fs) {
    const int hi = std::max(1, (int)std::floor(fs / kWorkRate));
    const int lo = std::max(1, (int)std::floor(fs / 60000.0));
    auto largestPrime = [](int v) {
        int lp = 1;
        for (int p = 2; p <= v; p++) while (v % p == 0) { lp = p; v /= p; }
        return lp;
    };
    int best = hi, bestPrime = largestPrime(hi);
    for (int d = hi; d >= lo; d--) {
        const int lp = largestPrime(d);
        if (lp <= 7) { best = d; bestPrime = lp; break; }
        if (lp < bestPrime) { best = d; bestPrime = lp; }
    }
    return best;
}

std::vector<int> splitFactors(int d) {
    std::vector<int> primes;
    for (int p = 2; d > 1;) {
        if (d % p == 0) { primes.push_back(p); d /= p; }
        else p++;
    }
    std::sort(primes.rbegin(), primes.rend());
    std::vector<int> stages;
    for (int p : primes) {
        if (!stages.empty() && stages.back() * p <= 8) stages.back() *= p;
        else stages.push_back(p);
    }
    return stages;
}

// FIR with real taps over a stream of T, one sample at a time, with a doubled history so that the dot product is contiguous
template <class T>
struct StreamFir {
    std::vector<float> h;
    std::vector<T> buf;
    size_t pos = 0;
    void design(std::vector<float> taps) {
        h = std::move(taps);
        std::reverse(h.begin(), h.end());
        buf.assign(2 * h.size(), T());
        pos = 0;
    }
    void reset() { std::fill(buf.begin(), buf.end(), T()); pos = 0; }
    // New taps mid-stream: the newest samples are kept, so the output moves to the new filter without a transient (design() would clear them)
    void redesign(std::vector<float> taps) {
        const size_t oldN = h.size(), m = taps.size();
        std::vector<T> win(m, T());                  // the newest min(m, oldN) samples, oldest first
        for (size_t k = 0; k < m && k < oldN; k++) win[m - 1 - k] = buf[pos + oldN - 1 - k];
        std::reverse(taps.begin(), taps.end());
        h = std::move(taps);
        buf.assign(2 * m, T());
        for (size_t i = 0; i < m; i++) buf[i] = buf[i + m] = win[i];
        pos = 0;
    }
    T push(T x) {
        const size_t n = h.size();
        buf[pos] = x;
        buf[pos + n] = x;
        pos = (pos + 1) % n;
        const T* p = &buf[pos];      // the oldest of the n newest samples
        T acc = T();
        for (size_t k = 0; k < n; k++) acc += p[k] * h[k];
        return acc;
    }
};

} // namespace

// the group delay of the receiver chain at 48 kHz (resampler, channel filter, matched filter) from a burst on the input to its centre on the link
// clock, measured with tests/dmr/test_dmr_slot_sync.cpp against the generator (the decimation stages are added in configure()); the exact
// resampler, when the decimated rate is not 48 kHz, adds kRxDelayRsSec (measured at 2, 8 and 10 Msps)
constexpr double kRxDelay48Sec = 2.0829e-3;
constexpr double kRxDelayRsSec = 0.4505e-3;

struct DmrReceiver::Impl {
    double inRate = 0;
    bool ready = false;

    // decimation to about 48 kHz and the exact conversion
    std::vector<Fir<cf32>> stages;
    ExactResampler rs;
    bool rsPass = true;
    std::vector<cf32> bufA, bufB, xa, clean;

    // 48 kHz chain
    cf32 dc = cf32(0, 0);
    uint64_t dcCount = 0;
    double ncoPhase = 0, ncoHz = 0;
    // Polarity: a mirrored spectrum (I and Q swapped by the radio or the file format) inverts every symbol, and in DMR the inverted voice sync is
    // the data sync, so the bursts are found but nothing decodes. While a carrier is there and no FEC block has decoded for 1 s, the discriminator
    // is turned over.
    bool invert = false, carrierSeen = false;
    bool chanAdapted = false;                // the channel filter is the adaptive one (locked, see adaptChan)
    double chanOffsetHz = 0;                 // the offset it was designed for
    int quietReports = 0;
    uint64_t lastOk = 0;
    double coarseHz = 0, coarsePhase = 0;   // mixed out at the input rate (see kCoarseHz)
    std::vector<cf32> coarseBuf;
    StreamFir<cf32> chan;
    StreamFir<float> mf;
    cf32 prevB = cf32(1, 0);
    Link link;

    // measurements
    double powAcc = 0;
    uint64_t powN = 0;
    float levelDb = -120;
    std::vector<cf32> specBuf;
    std::vector<float> win;
    std::vector<double> specPow;
    bool specFresh = true;
    Fft fft{kSpecN};
    std::vector<float> afcFrames;           // kAfcFrames x kSpecN
    std::vector<double> afcSum, afcPrefix;
    int afcHead = 0, afcFilled = 0;
    double afcPrev = 1e9;                   // the last estimate: a move needs two agreeing estimates
    int samplesSincePublish = 0;
    double noiseDbfs = -120, cnrDb = 0;
    bool noiseKnown = false;

    // output
    std::mutex mu;
    DmrTelemetry tel;
    uint64_t telSeq = 0;
    // Controls and callbacks are set from the interface thread while feed() runs: atomics, and a mutex for the callbacks.
    std::atomic<float> volume{1.f};
    std::atomic<int> listenSlot{0};
    std::atomic<uint64_t> encryptedSkipped{0};
    std::atomic<bool> muted{false}, silent{false};
    std::mutex cbMu;
    std::function<void(const float*, const float*, size_t)> tap;
    std::function<void(int, int, const uint8_t*)> voiceCb;
    // burst timing for the transmitter's slot sync (dmr_slot_sync.h): events of this feed() in link seconds, mapped to input time at its end
    struct TimingEv { double linkSec; int family, slot, at; };
    std::vector<TimingEv> timingEv;
    uint64_t inCount = 0;
    double rxDelay = 0;     // group delay of the decimation, channel and matched filters (configure())
    std::function<void(double, int, int, int)> timingCb;
    std::function<void(const std::string&)> logCb;

    // Voice: one vocoder state per time slot; only one slot is played at a time (the one whose voice came first, until it has been quiet for a while).
    std::unique_ptr<DmrAmbe> ambe[2];
    bool ambeOk = false;
    std::string ambePath;
    uint64_t voiceDecoded = 0, voiceTick = 0, lastTick[2] = {0, 0};
    int audioSlot = -1;                      // 0 or 1
    std::vector<float> aud8;                 // 8 kHz mono, not yet played
    std::vector<float> pcmOut, tapL;
    Up6 up;   // 8 -> 48 kHz (dsp/up6.h)
    std::unique_ptr<AudioOut> audioOut;

    // The voice monitor (voice_monitor.h) chooses which call is played: one at a time per mode, the user's mute / allow / priority lists,
    // hold, squelch. A silent receiver (a wide-capture carrier not listened to, a test) asks none unless one was set (setVoiceMonitor).
    voice::Monitor* monSet = nullptr;
    voice::CallInfo playing;                 // the call whose voice is in aud8
    voice::Monitor* activeMonitor() { return monSet ? monSet : silent.load() ? nullptr : &voice::monitor("dmr"); }

    void voiceBurstAudio(int slot, const Bits& vs) {
        const int s = slot == 2 ? 1 : 0;
        const int want = listenSlot.load();               // 0 the first slot heard, 1 or 2 only that slot
        if (want != 0 && want != slot) return;
        voice::Monitor* mon = activeMonitor();
        voice::CallInfo ci;
        if (mon) {
            const Link::VoiceCtx v = link.slotContext(slot);
            ci.src = v.src; ci.dst = v.dst; ci.group = v.kind != 1; ci.slot = slot; ci.emergency = v.emergency; ci.errorRate = v.ber; ci.alias = v.alias;
            if (v.kind == 2) ci.dst = 0xFFFFFF;
            if (v.cc >= 0) ci.access = "CC " + std::to_string(v.cc);
        }
        // an encrypted call is never decoded: no vocoder, no sound (the call log shows ENC)
        if (link.slotEncrypted(slot)) { encryptedSkipped++; if (mon) { ci.encrypted = true; mon->offer(ci); } return; }
        voiceTick++;
        if (mon) {
            if (!ambeOk) ambeOk = dmrAmbeAvailable(&ambePath);
            ci.codecMissing = !ambeOk;
            if (mon->offer(ci) != voice::Verdict::Play) return;
            audioSlot = s;
            lastTick[s] = voiceTick;
            playing = ci;
        } else {
            // a slot is dead after 8 voice bursts of either slot (about 240 ms: each slot sends one burst per 60 ms) without one of its own
            if (audioSlot >= 0 && audioSlot != s && voiceTick - lastTick[audioSlot] > 8) audioSlot = -1;
            lastTick[s] = voiceTick;
            if (audioSlot < 0) audioSlot = s;
            if (audioSlot != s) return;
        }
        if (!ambeOk) { ambeOk = dmrAmbeAvailable(&ambePath); if (!ambeOk) return; }   // (the monitor already said NoCodec)
        if (!ambe[s] || !ambe[s]->ok()) ambe[s] = std::make_unique<DmrAmbe>();   // again after a codec plug-in was installed while running
        if (!ambe[s]->ok()) { if (mon) mon->noteSound(voice::Monitor::Sound::CodecUnavailable); return; }
        int16_t pcm[480];
        ambe[s]->decodeBurstSoft(vs, link.voiceReliability(), pcm);
        if (mon) {   // "No audio: why" (voice_silence.h): a codec that only returns zeros
            bool any = false;
            for (int16_t v : pcm) if (v) { any = true; break; }
            mon->noteSound(any ? voice::Monitor::Sound::Decoded : voice::Monitor::Sound::DecodedSilent);
        }
        for (int16_t v : pcm) aud8.push_back(v / 32768.f);
        voiceDecoded++;
    }

    // 8 kHz mono -> 48 kHz stereo (linear interpolation), to the tap and the sound device
    void flushAudio() {
        if (aud8.empty()) return;
        voice::Monitor* mon = activeMonitor();
        if (mon) mon->audio(playing, aud8.data(), aud8.size(), 1, 8000);   // the call's recording (when on), at the codec's rate
        pcmOut.clear(); tapL.clear();
        for (float v : aud8) {
            up.push(v, [&](float o) { tapL.push_back(o); pcmOut.push_back(o); pcmOut.push_back(o); });
        }
        aud8.clear();
        std::function<void(const float*, const float*, size_t)> t;
        { std::lock_guard<std::mutex> lk(cbMu); t = tap; }
        if (t) t(tapL.data(), tapL.data(), tapL.size());
        if (silent.load() || !mon) return;
        voice::ensureOutput(audioOut, *mon);   // on the mode's output device
        audioOut->setVolume(volume.load() * mon->volume()); audioOut->setMuted(muted.load());
        if (audioOut->bufferedFrames() > 48000 * 3 / 2) audioOut->flush();
        audioOut->write(pcmOut.data(), (int)(pcmOut.size() / 2));
    }

    Impl() {
        win.resize(kSpecN);
        for (int i = 0; i < kSpecN; i++) win[i] = 0.5f * (1.f - (float)std::cos(2 * kPi * i / kSpecN));
        specPow.assign(kSpecN, 0.0);
        afcFrames.assign((size_t)kAfcFrames * kSpecN, 0.f);
        afcSum.assign(kSpecN, 0.0);
        specBuf.reserve(kSpecN);
        chan.design(lowpassTaps(kChanPass, kChanStop, kWorkRate, 55, 31));
        mf.design(rrcTaps(kSps, 6));
        link.onBurstTiming = [this](double sec, int family, int slot, int at) { if (timingEv.size() < 4096) timingEv.push_back({sec, family, slot, at}); };
        link.onVoiceBurst = [this](int slot, int pos, const Bits& vs) {
            voiceBurstAudio(slot, vs);
            std::function<void(int, int, const uint8_t*)> cb;
            { std::lock_guard<std::mutex> lk(cbMu); cb = voiceCb; }
            if (!cb) return;
            uint8_t b[27];
            bitsToBytes(vs, 0, 216, b);
            cb(slot, pos, b);
        };
        link.setLog([this](const std::string& line) {
            std::function<void(const std::string&)> cb;
            { std::lock_guard<std::mutex> lk(cbMu); cb = logCb; }
            if (cb) cb(line);
        });
        reset();
    }

    void configure(double fs, bool channel = false) {
        inRate = fs;
        inCount = 0;
        ready = false;
        stages.clear();
        if (fs < (channel ? kWorkRate : dmrTuning().minSampleRate) - 1) return;
        const int d = pickDecimation(fs);
        const std::vector<int> f = splitFactors(d);
        double r = fs;
        stages.assign(f.size(), Fir<cf32>());
        for (size_t i = 0; i < f.size(); i++) {
            const double out = r / f[i];
            const double pass = 22000.0, stop = std::max(pass + 4000.0, out - pass);
            stages[i].design(lowpassTaps(pass, std::min(stop, r * 0.5), r, 60, 9), f[i]);
            r = out;
        }
        const double fi = fs / d;
        rsPass = std::fabs(fi - kWorkRate) < 0.01;
        if (!rsPass && !rs.configure(fi, kWorkRate)) return;
        // linear-phase filters: half their length each; the 48 kHz part (channel filter, matched filter) is in kRxDelay48
        rxDelay = kRxDelay48Sec + (rsPass ? 0.0 : kRxDelayRsSec);
        {
            double rr = fs;
            for (const auto& st : stages) { rxDelay += 0.5 * (double)(st.taps() - 1) / rr; rr /= st.decim(); }
        }
        ready = true;
        reset();
    }

    void reset() {
        for (auto& s : stages) s.reset();
        if (!rsPass) rs.reset();
        dc = cf32(0, 0); dcCount = 0;
        ncoPhase = 0; ncoHz = 0; coarseHz = 0; coarsePhase = 0;
        histPos = 0; histN = 0; replayPending = false; replayMixHz = 0;
        invert = carrierSeen = false; quietReports = 0; lastOk = 0;
        if (chanAdapted) { chan.design(lowpassTaps(kChanPass, kChanStop, kWorkRate, 55, 31)); chanAdapted = false; chanOffsetHz = 0; }   // before lock: the fixed filter
        chan.reset(); mf.reset();
        prevB = cf32(1, 0);
        link.reset();
        ambe[0].reset(); ambe[1].reset(); audioSlot = -1; aud8.clear(); up.reset();
        powAcc = 0; powN = 0; levelDb = -120;
        specBuf.clear();
        std::fill(specPow.begin(), specPow.end(), 0.0);
        std::fill(afcFrames.begin(), afcFrames.end(), 0.f);
        std::fill(afcSum.begin(), afcSum.end(), 0.0);
        afcHead = 0; afcFilled = 0; afcPrev = 1e9;
        specFresh = true;
        samplesSincePublish = 0;
        noiseDbfs = -120; cnrDb = 0; noiseKnown = false;
        std::lock_guard<std::mutex> lk(mu);
        lastNow = 0;
        DmrTelemetry t;                  // the call log, the messages and the position history stay (clearResults)
        link.snapshot(t);
        tel = DmrTelemetry();
        tel.callLog = std::move(t.callLog); tel.messages = std::move(t.messages); tel.calls = t.calls;
        tel.locations = std::move(t.locations);
        tel.seq = ++telSeq;
    }

    // Clear and a loaded file, from any thread: the report at once, the link's own lists on the next feed() (mu)
    bool logReq = false;
    double lastNow = 0;                  // the link's clock at the last report (mu)
    std::vector<DmrCall> reqCalls;
    std::vector<DmrMessage> reqMsgs;
    uint64_t reqCount = 0;
    void takeRequests() {
        std::lock_guard<std::mutex> lk(mu);
        if (!logReq) return;
        logReq = false;
        const double dt = link.nowSec() - lastNow;   // the requested lists are on the report's clock
        for (auto& c : reqCalls) { c.startSec += dt; c.endSec += dt; }
        for (auto& m : reqMsgs) m.sec += dt;
        link.setLogs(std::move(reqCalls), std::move(reqMsgs), reqCount);
        reqCalls.clear(); reqMsgs.clear();
    }

    void feed(const cf32* x, size_t n) {
        if (!ready || n == 0) return;
        takeRequests();
        // not-a-number or absurd values (a damaged file, a driver fault) would poison the filters for good: they become zero
        bool bad = false;
        for (size_t i = 0; i < n; i++) {
            const float re = x[i].real(), im = x[i].imag();
            if (!(std::fabs(re) < 1e4f && std::fabs(im) < 1e4f)) { bad = true; break; }
        }
        if (bad) {
            clean.assign(x, x + n);
            for (auto& v : clean) if (!(std::fabs(v.real()) < 1e4f && std::fabs(v.imag()) < 1e4f)) v = cf32(0, 0);
            x = clean.data();
        }
        const cf32* cur = x;
        size_t cn = n;
        if (coarseHz != 0) {
            coarseBuf.resize(n);
            const double w = -2 * kPi * coarseHz / inRate;
            const cf32 stp((float)std::cos(w), (float)std::sin(w));
            cf32 ph((float)std::cos(coarsePhase), (float)std::sin(coarsePhase));
            for (size_t i = 0; i < n; i++) {
                coarseBuf[i] = x[i] * ph;
                ph *= stp;
                if ((i & 1023) == 1023) ph /= std::abs(ph);
            }
            coarsePhase = std::fmod(coarsePhase + w * (double)n, 2 * kPi);
            cur = coarseBuf.data();
        }
        for (size_t s = 0; s < stages.size(); s++) {
            std::vector<cf32>& dst = (s & 1) ? bufB : bufA;
            dst.clear();
            stages[s].process(cur, cn, dst);
            cur = dst.data(); cn = dst.size();
        }
        if (!rsPass) {
            xa.clear();
            rs.process(cur, cn, xa);
            cur = xa.data(); cn = xa.size();
        }
        for (size_t i = 0; i < cn; i++) sample48(cur[i]);
        flushAudio();
        inCount += n;
        reportTiming();
    }

    // The burst times of this block on the input clock (the time of the input sample at the burst centre, the filter delay removed) and on the
    // steady clock, taking the end of this block as now: the outbound ones go to DmrSlotClock::global() for the transmitter.
    void reportTiming() {
        if (timingEv.empty()) return;
        const double inEnd = (double)inCount / inRate, linkEnd = link.nowSec(), wallEnd = dmrSteadySec();
        std::function<void(double, int, int, int)> cb;
        { std::lock_guard<std::mutex> lk(cbMu); cb = timingCb; }
        for (const TimingEv& e : timingEv) {
            const double inSec = inEnd - (linkEnd - e.linkSec) - rxDelay;
            if (cb) cb(inSec, e.family, e.slot, e.at);
            if (e.family == 0) DmrSlotClock::global().observe(wallEnd - (inEnd - inSec), e.slot, e.at);
        }
        timingEv.clear();
    }

    // The last 0.3 s of the signal after the DC removal, kept so that a carrier found late (the coarse offset search needs 64 ms or more) is replayed
    // through the corrected oscillator: the sync of the first burst has usually gone by when the offset is known, and a short call has no second one.
    static constexpr size_t kHist = 14400;
    std::vector<cf32> hist = std::vector<cf32>(kHist);
    size_t histPos = 0, histN = 0;
    bool replayPending = false;
    double replayMixHz = 0;                  // extra mixing the stored samples need (the coarse oscillator moved)

    void chainSample(cf32 x) {
        const cf32 rot((float)std::cos(ncoPhase), (float)-std::sin(ncoPhase));
        ncoPhase += 2 * kPi * ncoHz / kWorkRate;
        if (ncoPhase > kPi) ncoPhase -= 2 * kPi; else if (ncoPhase < -kPi) ncoPhase += 2 * kPi;
        const cf32 yb = chan.push(x * rot);
        powAcc += std::norm(yb); powN++;
        // FM discriminator in Hz
        const cf32 p = yb * std::conj(prevB);
        prevB = yb;
        const float d = (float)(std::atan2(p.imag(), p.real()) * (kWorkRate / (2 * kPi)));
        const float y = mf.push(invert ? -d : d);
        link.push(y);
        const double nd = link.takeNcoDelta();
        if (nd != 0) ncoHz += nd;
    }

    void replay() {
        replayPending = false;
        if (histN == 0) return;
        chan.reset(); mf.reset();
        prevB = cf32(1, 0);
        link.rewind(histN);
        const double w = -2 * kPi * replayMixHz / kWorkRate;
        const cf32 stp((float)std::cos(w), (float)std::sin(w));
        cf32 ph(1.f, 0.f);
        const size_t start = (histPos + kHist - histN) % kHist;
        for (size_t i = 0; i < histN; i++) {
            cf32& h = hist[(start + i) % kHist];
            if (replayMixHz != 0) { h *= ph; ph *= stp; if ((i & 255) == 255) ph /= std::abs(ph); }
            chainSample(h);
        }
        replayMixHz = 0;
    }

    void sample48(cf32 xin) {
        // DC: the radio's spike sits in the middle of the channel. A fast start, then 0.1 s.
        const float a = (float)(1.0 / std::min<double>((double)++dcCount, 4800.0));
        dc += (xin - dc) * a;
        const cf32 x = xin - dc;
        hist[histPos] = x;
        histPos = (histPos + 1) % kHist;
        if (histN < kHist) histN++;
        // spectrum frames
        specBuf.push_back(x);
        if ((int)specBuf.size() == kSpecN) { spectrumFrame(); specBuf.clear(); }
        if (replayPending) replay();       // includes this sample
        else chainSample(x);
        if (++samplesSincePublish >= kPublishSamples) { publish(); adaptChan(); }
    }

    // Adaptive channel filter (see adaptive_chan.h): once locked, the pass band follows the measured offset, checked every publish (0.25 s).
    void adaptChan() {
        if (!link.locked()) return;
        const double off = coarseHz + ncoHz;
        if (chanAdapted && !adaptiveChanNeedsRedesign(chanOffsetHz, off)) return;
        const ChanBand b = adaptiveChanBand(kChanPass, kChanStop, kChanHalfWidthHz, off, true);
        chan.redesign(lowpassTaps(b.pass, b.stop, kWorkRate, 55, 31));   // keeps the delay line: no transient inside a burst
        chanAdapted = true; chanOffsetHz = off;
    }

    void spectrumFrame() {
        std::vector<cf32> buf(kSpecN);
        for (int i = 0; i < kSpecN; i++) buf[i] = specBuf[i] * win[i];
        fft.forward(buf.data());
        double ww = 0;
        for (float w : win) ww += (double)w * w;
        const double norm = 1.0 / ((double)kSpecN * ww);
        float* fr = &afcFrames[(size_t)afcHead * kSpecN];
        for (int k = 0; k < kSpecN; k++) {
            const double pw = (double)std::norm(buf[k]) * norm;
            specPow[k] = specFresh ? pw : specPow[k] + (pw - specPow[k]) * 0.1;
            afcSum[k] += pw - (double)fr[k];
            fr[k] = (float)pw;
        }
        specFresh = false;
        afcHead = (afcHead + 1) % kAfcFrames;
        if (afcFilled < kAfcFrames) afcFilled++;
        if (afcFilled >= kAfcFastFrames) coarseCarrier(afcFilled < kAfcFrames);
    }

    // Where is the carrier? Only while no slot is followed. The estimate is the centre of the strongest +-2.5 kHz window, refined by the centroid of the
    // power above the noise floor (the lowest quarter of the bins within +-21 kHz, which the decimation filters pass: the channel covers less than a
    // quarter of them, wherever it is).
    void coarseCarrier(bool fast = false) {
        const double minRatio = fast ? kAfcFastRatio : kAfcMinRatio;
        const double binHz = kWorkRate / kSpecN;
        // the summed spectrum in order of frequency, bin j at (j - N/2) * binHz, and its running sum
        std::vector<double>& ps = afcPrefix;
        ps.assign((size_t)kSpecN + 1, 0.0);
        for (int j = 0; j < kSpecN; j++) ps[(size_t)j + 1] = ps[(size_t)j] + afcSum[(size_t)((j + kSpecN / 2) % kSpecN)];
        auto jOf = [&](double f) { return std::max(0, std::min(kSpecN, (int)std::ceil(f / binHz) + kSpecN / 2)); };    // first bin at or above f
        auto sumRange = [&](double lo, double hi) { const int a = jOf(lo), b = jOf(hi + 1e-9); return b > a ? ps[(size_t)b] - ps[(size_t)a] : 0.0; };
        auto binsIn = [&](double lo, double hi) { return std::max(0, jOf(hi + 1e-9) - jOf(lo)); };
        std::vector<double> fl;
        for (int j = jOf(-21000.0); j < jOf(21000.0); j++) fl.push_back(afcSum[(size_t)((j + kSpecN / 2) % kSpecN)]);
        if (fl.size() < 16) return;
        std::nth_element(fl.begin(), fl.begin() + (ptrdiff_t)(fl.size() / 4), fl.end());
        const double n0 = fl[fl.size() / 4] * 1.3;     // a quartile of the noise lies a little below its mean
        if (n0 <= 0) return;
        // near the present centre first (+-8 kHz: a stronger channel 12.5 kHz away must not pull the search off a weaker wanted one), then the
        // whole range for a radio that is far off
        double best = 0, bestC = 0;
        int bestBins = 1;
        for (const double range : {8000.0, kAfcRange}) {
            best = 0;
            for (double c = -range; c <= range; c += binHz) {
                const double sum = sumRange(c - kAfcHalfWidth, c + kAfcHalfWidth);
                if (sum > best) { best = sum; bestC = c; bestBins = std::max(1, binsIn(c - kAfcHalfWidth, c + kAfcHalfWidth)); }
            }
            // A peak at the edge of the near range with more power beyond it is the skirt of a carrier outside the range (a strong neighbour on the next
            // channel), not a carrier: its centroid would pull the oscillator off the wanted channel. Look further out instead.
            if (range < kAfcRange && best >= minRatio * n0 * bestBins && std::fabs(bestC) > range - 1500.0) {
                const double out = bestC > 0 ? 1500.0 : -1500.0;
                if (sumRange(bestC + out - kAfcHalfWidth, bestC + out + kAfcHalfWidth) > 1.05 * best) best = 0;
            }
            if (best >= minRatio * n0 * bestBins) break;
        }
        if (best < minRatio * n0 * bestBins) { afcPrev = 1e9; return; }
        double num = 0, den = 0;
        for (int j = jOf(bestC - kAfcHalfWidth - 500.0); j < jOf(bestC + kAfcHalfWidth + 500.0); j++) {
            const double f = (j - kSpecN / 2) * binHz;
            const double e = std::max(afcSum[(size_t)((j + kSpecN / 2) % kSpecN)] - n0, 0.0);
            num += f * e; den += e;
        }
        if (den <= 0) return;
        const double est = num / den;
        // a lone carrier on the 12.5 kHz channel raster of the tuned frequency is the neighbouring channel, not ours with a radio error that
        // happens to be one channel: the user is told nothing decodes rather than shown another channel's calls
        if (std::fabs(std::fabs(coarseHz + est) - 12500.0) < 1500.0) { afcPrev = 1e9; return; }
        carrierSeen = true;
        if (link.locked()) { afcPrev = 1e9; return; }
        const bool agree = std::fabs(est - afcPrev) < 400.0;
        afcPrev = est;
        if (!agree || std::fabs(est - ncoHz) < kAfcMinStep) return;
        link.shiftOffset(est - ncoHz);
        // syncs found far off the centre were measured through the edge of the channel filter: their levels are wrong
        if (std::fabs(est - ncoHz) > 3000) link.forgetCalibration();
        const double prevCoarse = coarseHz;
        const double total = coarseHz + est;
        if (std::fabs(total) > kCoarseHz) { coarseHz = total; ncoHz = 0; }
        else { coarseHz = 0; ncoHz = total; }
        link.setCentre(total);
        afcPrev = 1e9;
        replayPending = true;
        replayMixHz = coarseHz - prevCoarse;
        if (coarseHz != prevCoarse) { std::fill(afcFrames.begin(), afcFrames.end(), 0.f); std::fill(afcSum.begin(), afcSum.end(), 0.0); afcHead = 0; }
        afcFilled = 0;      // the spectrum is taken before the oscillator, but let the filters and the sync search settle for a moment
    }

    void publish() {
        samplesSincePublish = 0;
        DmrTelemetry t;
        link.snapshot(t);
        if (t.blocksOk != lastOk) { lastOk = t.blocksOk; quietReports = 0; }
        else if (carrierSeen && ++quietReports >= 4) {
            quietReports = 0;
            invert = !invert;
            link.dropTracks();
            std::function<void(const std::string&)> cb;
            { std::lock_guard<std::mutex> lk(cbMu); cb = logCb; }
            if (cb) cb(invert ? "DMR: nothing decodes on a carrier: trying the inverted spectrum (I and Q swapped)" : "DMR: back to the normal spectrum");
        }
        carrierSeen = false;
        // level in the channel
        if (powN) levelDb = (float)(10 * std::log10(std::max(powAcc / (double)powN, 1e-12)));
        powAcc = 0; powN = 0;
        t.levelDbfs = levelDb;
        // noise floor beside the channel (the decimation filters keep the band up to 22 kHz) and the power in 12.5 kHz
        if (!specFresh) {
            const double binHz = kWorkRate / kSpecN;
            double nsum = 0; int nn = 0;
            for (int k = 0; k < kSpecN; k++) {
                const double f = (k < kSpecN / 2 ? k : k - kSpecN) * binHz;
                if (std::fabs(f) >= 19500.0 && std::fabs(f) <= 22500.0) { nsum += specPow[k]; nn++; }
            }
            double inBand = 0; int ni = 0;
            for (int k = 0; k < kSpecN; k++) {
                const double f = (k < kSpecN / 2 ? k : k - kSpecN) * binHz;
                if (std::fabs(f) <= 6250.0) { inBand += specPow[k]; ni++; }
            }
            if (nn > 0 && nsum > 0) {
                const double nb = nsum / nn;
                const double nin = nb * ni;
                noiseDbfs = 10 * std::log10(std::max(nin, 1e-14));
                const double sig = std::max(inBand - nin, 0.0);
                cnrDb = sig > 0 ? (float)(10 * std::log10(sig / nin)) : 0.f;
                noiseKnown = true;
            }
            t.noiseDbfs = noiseKnown ? (float)noiseDbfs : -120.f;
            t.cnrDb = noiseKnown ? (float)cnrDb : 0.f;
            // 128 bins from -12 to +12 kHz, relative to the strongest
            t.spectrumDb.assign(128, -100.f);
            double mx = 1e-20;
            std::vector<double> sp(128, 0.0);
            for (int b = 0; b < 128; b++) {
                const double f0 = -12000.0 + b * 187.5;
                double s = 0; int c = 0;
                for (int k = 0; k < kSpecN; k++) {
                    const double f = (k < kSpecN / 2 ? k : k - kSpecN) * binHz;
                    if (f >= f0 && f < f0 + 187.5) { s += specPow[k]; c++; }
                }
                sp[b] = c ? s / c : 0.0;
                mx = std::max(mx, sp[b]);
            }
            for (int b = 0; b < 128; b++) t.spectrumDb[b] = (float)(10 * std::log10(std::max(sp[b] / mx, 1e-10)));
        }
        t.cfoHz = coarseHz + ncoHz + link.cfoResidualHz();
        t.voiceDecoded = voiceDecoded; t.audioSlot = audioSlot + 1;
        t.ambe = ambeOk || dmrAmbeAvailable(&ambePath); ambeOk = t.ambe; t.ambePath = ambePath;
        std::lock_guard<std::mutex> lk(mu);
        lastNow = link.nowSec();
        t.seq = ++telSeq;
        tel = std::move(t);
    }
};

DmrReceiver::DmrReceiver() : p_(std::make_unique<Impl>()) {}
DmrReceiver::~DmrReceiver() = default;

void DmrReceiver::configure(double inputRateHz) { p_->configure(inputRateHz); }
void DmrReceiver::configureChannel(double inputRateHz) { p_->configure(inputRateHz, true); }
bool DmrReceiver::ready() const { return p_->ready; }
void DmrReceiver::reset() { if (p_->ready) p_->reset(); }
void DmrReceiver::feed(const cf32* x, size_t n) { p_->feed(x, n); }
bool DmrReceiver::telemetry(DmrTelemetry& out, uint64_t lastSeq) {
    std::lock_guard<std::mutex> lk(p_->mu);
    if (p_->tel.seq == lastSeq || p_->tel.seq < lastSeq) return false;
    out = p_->tel;
    return true;
}
void DmrReceiver::clearResults() {
    std::lock_guard<std::mutex> lk(p_->mu);
    p_->tel.callLog.clear(); p_->tel.messages.clear(); p_->tel.locations.clear(); p_->tel.calls = 0;
    p_->reqCalls.clear(); p_->reqMsgs.clear(); p_->reqCount = 0; p_->logReq = true;
    p_->tel.seq = ++p_->telSeq;
}
std::string DmrReceiver::saveResults() const {
    std::lock_guard<std::mutex> lk(p_->mu);
    return results::pack(p_->lastNow, p_->tel.callLog, p_->tel.messages, p_->tel.calls);
}
bool DmrReceiver::loadResults(const std::string& blob) {
    double t0 = 0;
    std::vector<DmrCall> calls;
    std::vector<DmrMessage> msgs;
    uint64_t n = 0;
    if (!results::unpack(blob, t0, calls, msgs, n)) return false;
    std::lock_guard<std::mutex> lk(p_->mu);
    const double dt = p_->lastNow - t0;
    for (auto& c : calls) { c.startSec += dt; c.endSec += dt; c.active = false; }
    for (auto& m : msgs) m.sec += dt;
    p_->tel.callLog = calls; p_->tel.messages = msgs; p_->tel.calls = n;
    p_->reqCalls = std::move(calls); p_->reqMsgs = std::move(msgs); p_->reqCount = n; p_->logReq = true;
    p_->tel.seq = ++p_->telSeq;
    return true;
}
void DmrReceiver::setLogCallback(std::function<void(const std::string&)> cb) { std::lock_guard<std::mutex> lk(p_->cbMu); p_->logCb = std::move(cb); }
void DmrReceiver::setVolume(float v) { p_->volume = std::max(0.f, std::min(1.f, v)); }
void DmrReceiver::setMuted(bool m) { p_->muted = m; }
void DmrReceiver::setSilent(bool s) { p_->silent = s; }
void DmrReceiver::setVoiceMonitor(voice::Monitor* m) { p_->monSet = m; }
void DmrReceiver::setListenSlot(int s) { p_->listenSlot = s == 1 || s == 2 ? s : 0; }
uint64_t DmrReceiver::encryptedBurstsSkipped() const { return p_->encryptedSkipped; }
void DmrReceiver::setAudioTap(std::function<void(const float*, const float*, size_t)> cb) { std::lock_guard<std::mutex> lk(p_->cbMu); p_->tap = std::move(cb); }
void DmrReceiver::setBurstTimingCallback(std::function<void(double, int, int, int)> cb) { std::lock_guard<std::mutex> lk(p_->cbMu); p_->timingCb = std::move(cb); }
void DmrReceiver::setVoiceCallback(std::function<void(int, int, const uint8_t*)> cb) { std::lock_guard<std::mutex> lk(p_->cbMu); p_->voiceCb = std::move(cb); }

ModeTuning dmrTuning() {
    ModeTuning t;
    t.stdMode = 11; t.id = "dmr"; t.name = "DMR";
    t.minMhz = 30; t.maxMhz = 1000; t.defMhz = 446.10625;       // PMR446 digital channel 1 (12.5 kHz channels from 446.10625 MHz)
    t.sampleRate = 2400000.0; t.basebandHz = 1750000.0; t.bandwidthMhz = 0.0125;
    t.minSampleRate = 1000000.0;
    return t;
}

} // namespace dect2
