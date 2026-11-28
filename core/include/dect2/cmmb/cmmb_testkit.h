// CMMB test kit: runs the test signal through a channel of impairments into the receiver and counts the
// numbered test packets that come out. Used by the tests and by cmmbtool. Header only; not part of the
// receiver.
//
// The shape follows dect2/dtmb/dtmb_testkit.h: a Scenario describes the signal and the impairments, run()
// plays it and returns what came out.
#pragma once
#include "dect2/cmmb/cmmb_gen.h"
#include "dect2/cmmb/cmmb_rx.h"
#include "dect2/common/stable_random.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>

namespace dect2::cmmb::kit {

// How the signal is played and what is done to it on the way.
struct Scenario {
    SignalConfig sc;              // the signal itself: the tx configuration, the rate, the SNR, the offsets, the echoes
    double seconds = 2.0;         // how much signal to play
    int chunkMode = 0;            // 0: 16384 samples at a time, 1: a mix of odd sizes
    bool quantise = true;         // 8 bits like the radio
    double levelDb = 0;           // gain in front of the quantiser (the signal, the carrier wave and the impulses alike)
    double iqGainDb = 0;          // the imbalance of the receiver
    double iqPhaseDeg = 0;        // the phase error of the receiver
    cf32 dc{0, 0};                // the DC offset added before the quantisation (full scale = 1)
    double toneDb = -100;         // a carrier wave at toneDb relative to the signal power
    double toneHz = 0;            // its frequency from the centre
    double gapAt = -1, gapSec = 0;// a dropout: the samples are zeros
    double resetAt = -1;          // the receiver is reset at this time
    int threads = 2;              // decoder threads, 0 = decode inside feed() (no drops, deterministic)
    uint32_t seed = 1;            // the seed of the numbered packets
    uint64_t rngSeed = 12;
    double rxBwMhz = 8;           // the channel width the receiver is set to
    bool verbose = false;
};

// What came out of the run.
struct Result {
    uint64_t good = 0, wrong = 0, missing = 0, backwards = 0;   // the numbered test packets
    double firstGoodSec = -1, lastGoodSec = -1;
    uint64_t goodAfterReset = 0;
    uint64_t dropped = 0;         // the samples the radio lost
    Telemetry tel;
    uint64_t seqBack = 0;
    double rxCpu = 0, signalSec = 0;
    std::vector<std::string> log;
};

inline double threadCpuSeconds() {
    timespec ts;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

// The default signal: QPSK, rate 1/2, RS(240,224), scrambler option 0.
inline SignalConfig makeSignal(Modulation mod = Modulation::Qpsk, LdpcRate rate = LdpcRate::Half,
                                RsCode rs = RsCode::R224, double snr = 40) {
    SignalConfig sc;
    sc.rate = 10e6;
    sc.snrDb = snr;
    sc.tx.mod = mod;
    sc.tx.rate = rate;
    sc.tx.rs = rs;
    sc.tx.scramblerOption = 0;
    sc.tx.txIdIndex = 0;
    sc.tx.slotNumber = 0;
    return sc;
}

// Plays the signal into the receiver and counts the packets.
inline Result run(const Scenario& o) {
    Result r;
    Signal sig(o.sc, testPacketSource(o.seed));
    CmmbReceiver rx;
    rx.configure(o.sc.rate, o.rxBwMhz > 0 ? o.rxBwMhz : 8.0);
    // The 4.4 system information does not carry the constellation, the rate or the
    // Reed-Solomon code, so the receiver has to be told: here it runs in the configuration
    // of the signal that is played into it.
    rx.setConfig(o.sc.tx);
    rx.setDecoderThreads(o.threads);

    uint32_t expect = 0xFFFFFFFFu;
    double now = 0;
    bool afterReset = false;
    rx.setPacketCallback([&](const uint8_t* p, size_t n, double) {
        for (size_t i = 0; i < n; i++) {
            uint32_t num = 0xFFFFFFFFu;
            if (checkTestPacket(p + i * 188, o.seed, &num)) {
                r.good++;
                if (afterReset) r.goodAfterReset++;
                if (r.firstGoodSec < 0) r.firstGoodSec = now;
                r.lastGoodSec = now;
                if (expect != 0xFFFFFFFFu) {
                    if (num < expect) r.backwards++;
                    else r.missing += num - expect;
                }
                expect = num + 1;
            } else {
                r.wrong++;
            }
        }
    });
    rx.setLogCallback([&](const std::string& s) { r.log.push_back(s); });

    const size_t total = (size_t)(o.seconds * o.sc.rate);
    std::vector<cf32> buf;
    std::mt19937 rng(o.rngSeed);
    dect2::normal_distribution<float> nd(0.f, 1.f);
    dect2::uniform_real_distribution<double> ur(0.0, 1.0);
    const float gI = (float)std::pow(10.0, o.iqGainDb / 40.0), gQ = 1.f / gI;
    const float sp = (float)std::sin(o.iqPhaseDeg * 3.14159265 / 180.0);
    const float cp = (float)std::cos(o.iqPhaseDeg * 3.14159265 / 180.0);
    const double sigPower = (double)o.sc.rms * o.sc.rms;
    const float toneAmp = o.toneDb > -90 ? (float)std::sqrt(sigPower * std::pow(10.0, o.toneDb / 10.0)) : 0.f;
    const double toneStep = 2.0 * 3.14159265358979 * o.toneHz / o.sc.rate;
    const float lvl = (float)std::pow(10.0, o.levelDb / 20.0);
    static const size_t odd[] = {1, 7, 4096, 65536, 3, 1000, 12345, 65535, 17, 8191};
    size_t oddIdx = 0;
    uint64_t last = 0, produced = 0;
    double cpu = 0, tonePhase = 0;

    while (produced < total) {
        size_t n = o.chunkMode == 0 ? 16384 : (produced < 3000 ? 1 : produced < 6000 ? 7 : odd[oddIdx++ % 10]);
        n = std::min(n, total - (size_t)produced);
        buf.resize(n);
        sig.generate(buf.data(), n);
        now = (double)produced / o.sc.rate;
        for (size_t i = 0; i < n; i++) {
            cf32 v = buf[i];
            if (toneAmp > 0) {
                v += toneAmp * cf32((float)std::cos(tonePhase), (float)std::sin(tonePhase));
                tonePhase += toneStep;
                if (tonePhase > 6.283185307) tonePhase -= 6.283185307;
            }
            v *= lvl;
            float re = v.real(), im = v.imag();
            if (o.iqGainDb != 0 || o.iqPhaseDeg != 0) {
                const float a = re * gI, b = im * gQ;
                re = a;
                im = b * cp + a * sp;
            }
            re += o.dc.real();
            im += o.dc.imag();
            if (o.quantise) {
                re = std::round(std::min(127.f, std::max(-128.f, re * 128.f))) / 128.f;
                im = std::round(std::min(127.f, std::max(-128.f, im * 128.f))) / 128.f;
            }
            buf[i] = cf32(re, im);
        }
        const bool inGap = o.gapAt >= 0 && now >= o.gapAt && now < o.gapAt + o.gapSec;
        if (o.resetAt >= 0 && !afterReset && now >= o.resetAt) {
            rx.reset();
            afterReset = true;
        }
        const double c0 = threadCpuSeconds();
        if (inGap) {
            for (auto& v : buf) v = cf32(0, 0);
        }
        rx.feed(buf.data(), n);
        cpu += threadCpuSeconds() - c0;
        produced += n;

        Telemetry t;
        if (rx.telemetry(t, last)) {
            if (t.seq < last) r.seqBack++;
            last = t.seq;
            r.tel = t;
            if (o.verbose)
                printf("      t=%.2f state %d slot %d ok %llu bad %llu packets %llu good %llu missing %llu\n", now, t.state,
                       t.slotNumber, (unsigned long long)t.blocksOk, (unsigned long long)t.blocksBad,
                       (unsigned long long)t.packets, (unsigned long long)r.good, (unsigned long long)r.missing);   // DIAG-TEMP
            if (o.verbose) printf("      DIAG-TEMP mer %.2f cn %.2f cfo %.1f\n", t.merDb, t.snrDb, t.cfoHz);   // DIAG-TEMP
        }
    }
    const double c0 = threadCpuSeconds();
    rx.flush();
    cpu += threadCpuSeconds() - c0;
    rx.telemetry(r.tel, 0);
    r.rxCpu = cpu;
    r.signalSec = o.seconds;
    return r;
}

} // namespace dect2::cmmb::kit
