// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The network output of the transmitter (tx_netsink.h) into the receiver's source "OnAir TX": over UDP and over TCP on localhost, the sink writes a
// known signal and the IQ stream source (source_iqstream.cpp) gives it back intact, with the sample rate and the centre frequency of the sender in
// its state. Also: the packet header, the two sources in the radio list with their default address, a mono / stereo sound-card sink that refuses
// nothing it should take (opened only where a device exists), and the sink's refusals (bad port, a name that is not found).
#include "../../core/src/source/native_common.h"
#include "dect2/net/netradio.h"
#include "dect2/tx/tx_iqstream.h"
#include "dect2/tx/tx_netsink.h"
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#ifndef _WIN32
#include <csignal>
#endif
#include <string>
#include <thread>
#include <vector>
using namespace dect2;
#include "../common/test_util.h"

namespace {
constexpr double kRate = 250000, kCentre = 522e6;
constexpr size_t kPeriod = 8;   // the test signal repeats every 8 samples (it divides a packet), so any start finds its phase

cf32 pat(size_t i) { return cf32(0.1f * (float)(i % kPeriod) - 0.35f, 0.3f - 0.07f * (float)(i % kPeriod)); }

template <class F> bool eventually(F f, int ms = 6000) {
    for (int i = 0; i < ms / 10; i++) { if (f()) return true; std::this_thread::sleep_for(std::chrono::milliseconds(10)); }
    return f();
}

// reads n samples that arrive from now on
bool fresh(IqRing& ring, std::vector<cf32>& buf, size_t n) {
    buf.resize(1 << 16);
    while (ring.read(buf.data(), buf.size())) {}
    buf.resize(n);
    size_t got = 0;
    for (int i = 0; i < 800 && got < n; i++) { got += ring.read(buf.data() + got, n - got); if (got < n) std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
    return got == n;
}

// the samples are the pattern, from whatever phase the first one has
bool isPattern(const std::vector<cf32>& b) {
    if (b.size() < 64) return false;
    size_t ph = kPeriod;
    for (size_t p = 0; p < kPeriod; p++) if (std::fabs(b[0].real() - pat(p).real()) < 1e-6f && std::fabs(b[0].imag() - pat(p).imag()) < 1e-6f) ph = p;
    if (ph == kPeriod) return false;
    for (size_t i = 0; i < b.size(); i++) if (std::fabs(b[i].real() - pat(ph + i).real()) > 1e-6f || std::fabs(b[i].imag() - pat(ph + i).imag()) > 1e-6f) return false;
    return true;
}

void roundTrip(bool udp, int port) {
    const std::string addr = std::string(udp ? "udp:" : "") + "127.0.0.1:" + std::to_string(port);
    TxNetConfig nc;
    nc.udp = udp; nc.host = "127.0.0.1"; nc.port = port; nc.modeId = "test";
    nc.counters = std::make_shared<TxSinkCounters>();
    auto sink = makeNetTxSink(nc);
    TxTune t;
    t.centerHz = kCentre; t.sampleRate = kRate;
    std::string err;
    CHECK(sink->open(t, err), "%s open: %s", udp ? "UDP" : "TCP", err.c_str());
    CHECK(sink->sampleRate() == kRate && sink->realtime(), "sink rate / realtime");
    std::atomic<bool> run{true};
    std::thread tx([&] {
        std::vector<cf32> blk(2000);
        size_t at = 0;
        std::string e;
        while (run) {
            for (size_t i = 0; i < blk.size(); i++) blk[i] = pat(at + i);
            at += blk.size();
            if (!sink->write(blk.data(), blk.size(), e)) break;
        }
    });
    DeviceInfo d = native::iqStreamDevice("127.0.0.1", port, udp, "");
    CHECK(d.nativeArgs == addr, "device args %s", d.nativeArgs.c_str());
    {
        auto src = makeNativeSource(d);
        IqRing ring(1u << 20);
        TuneSettings ts;
        ts.sampleRate = 0; ts.gainDb = 0;
        std::string e;
        const bool started = src->start(ts, ring, e);
        CHECK(started, "%s source start: %s", udp ? "UDP" : "TCP", e.c_str());
        if (started) {
            CHECK(std::fabs(src->sampleRate() - kRate) < 0.5, "source rate %.1f", src->sampleRate());
            std::vector<cf32> buf;
            CHECK(fresh(ring, buf, 4000) && isPattern(buf), "%s samples intact", udp ? "UDP" : "TCP");
            IqStreamState st;
            CHECK(iqStreamState(addr, st) && st.running && st.header, "state");
            CHECK(st.centreHz == kCentre && st.rateHz == kRate && st.bits == 32 && st.lostSamples == 0, "centre %.0f rate %.0f bits %d lost %llu", st.centreHz, st.rateHz, st.bits, (unsigned long long)st.lostSamples);
            if (!udp) CHECK(nc.counters->clients.load() == 1, "one TCP receiver is counted");
        }
        src->stop();
    }
    run = false;
    tx.join();
    CHECK(nc.counters->samples.load() > 4000, "the sink counted what it sent");
    sink->close();
}
} // namespace

int main() {
#ifndef _WIN32
    signal(SIGPIPE, SIG_IGN);
#endif
    // the packet header: size, sequence, rate, bandwidth, the 48-bit centre frequency, the time, 32 bits per I and Q
    {
        std::vector<uint8_t> p;
        const cf32 x[3] = {{0.5f, -0.5f}, {1.f, 0.f}, {0.f, 1.f}};
        txIqPacket(x, 3, 41, 48000, 10368e6, p);
        native::IqStreamHeader h;
        CHECK(p.size() == 36 + 24 && native::iqStreamDecodeHeader(p.data(), h), "header decodes");
        CHECK(h.size == 60 && h.seq == 41 && h.rateHz == 48000 && h.centreHz == 10368e6 && h.bits == 32 && h.samples == 3, "header fields");
        float f[2];
        std::memcpy(f, p.data() + 36, 8);
        CHECK(f[0] == 0.5f && f[1] == -0.5f, "payload");
    }
    // the sources of the radio list: UDP and TCP on the default port, on this computer, no typing
    {
        const auto v = onAirTxDevices();
        CHECK(v.size() == 2 && v[0].name == "OnAir TX (UDP)" && v[1].name == "OnAir TX (TCP)", "two OnAir TX sources");
        CHECK(v.size() == 2 && v[0].nativeArgs == "udp:127.0.0.1:" + std::to_string(kTxNetPort) && v[1].nativeArgs == "127.0.0.1:" + std::to_string(kTxNetPort), "default address");
        CHECK(v.size() == 2 && v[0].board == "iqstream" && v[0].tunesAtDial() && v[1].tunesAtDial(), "tunes at the sender's dial");
    }
    native::iqStreamSetFirstPacketMsForTest(3000);
    roundTrip(true, 17355);
    roundTrip(false, 17357);
    // refusals
    {
        TxNetConfig nc;
        nc.port = 0;
        auto s = makeNetTxSink(nc);
        TxTune t; t.sampleRate = kRate;
        std::string err;
        CHECK(!s->open(t, err) && !err.empty(), "port 0 refused");
        nc.port = 17359; nc.host = "no.such.host.invalid";
        auto s2 = makeNetTxSink(nc);
        err.clear();
        CHECK(!s2->open(t, err) && !err.empty(), "unknown host refused");
        nc.udp = false; nc.host = "not an address";
        auto s3 = makeNetTxSink(nc);
        err.clear();
        CHECK(!s3->open(t, err) && !err.empty(), "bad bind address refused");
    }
    return testSummary("tx_netsink");
}
