// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The IQ stream source (source_iqstream.cpp) against a fake sender on localhost: the 36-byte header (the 48-bit frequency, the three
// sample types, sizes that do not fit), the samples of each type and the gain, the interpolation of a narrow stream, what the stream
// says of itself (iqStreamState), a sender that retunes, a sequence gap, a sender that closes, one that changes its sample rate (the
// source opens the stream again, and the engine starts its receivers again at the next retune), one that sends nothing or something
// else, and the network radio list. Then the same over UDP, and a stream without a header (IqStreamRaw): every sample type, the bytes
// left out in front, pairs that arrive in pieces.
#include "../../core/src/net/tcp_client.h"
#include "../../core/src/source/native_common.h"
#include "dect2/engine/engine.h"
#include "dect2/net/netradio.h"
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <thread>
#include <vector>
#ifndef _WIN32
#include <csignal>
#endif

using namespace dect2;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

template <class F> static bool eventually(F f, int ms = 6000) {
    for (int i = 0; i < ms / 10; i++) { if (f()) return true; std::this_thread::sleep_for(std::chrono::milliseconds(10)); }
    return f();
}

static void put32(std::string& s, uint32_t v) { for (int b = 0; b < 4; b++) s += (char)(v >> (8 * b) & 255); }

// One packet: every pair is I = 0.25, Q = -0.5 in the sample type asked for (8-bit: 25 and -50 with the scale 100)
static std::string packet(uint32_t seq, uint32_t rate, uint32_t bw, uint64_t centre, int bits, int pairs) {
    std::string s;
    const uint32_t size = 36 + (bits == 8 ? 4 : 0) + (uint32_t)pairs * (uint32_t)bits / 4;
    put32(s, size); put32(s, seq); put32(s, rate); put32(s, bw);
    put32(s, (uint32_t)centre);
    const uint64_t ns = 1700000000000000000ull + (uint64_t)seq * 1000000;
    put32(s, (uint32_t)ns); put32(s, (uint32_t)(ns >> 32));
    put32(s, (uint32_t)(centre >> 32) << 16 | 2);
    put32(s, 0x20000u | (bits == 8 ? 0x100u : 0u) | (uint32_t)bits);
    if (bits == 8) { const float sc = 100.f; uint32_t u; std::memcpy(&u, &sc, 4); put32(s, u); }
    for (int i = 0; i < pairs; i++) {
        if (bits == 32) { const float a = 0.25f, b = -0.5f; uint32_t u; std::memcpy(&u, &a, 4); put32(s, u); std::memcpy(&u, &b, 4); put32(s, u); }
        else if (bits == 16) { s += (char)0x00; s += (char)0x34; s += (char)0x00; s += (char)0xB8; }   // half floats: 0.25 and -0.5
        else { s += (char)25; s += (char)-50; }
    }
    return s;
}

struct Fake {
    sock_t ls = kBadSock;
    int port = 0;
    std::thread th;
    std::atomic<bool> run{true};
    std::atomic<uint32_t> rate{200000}, bw{150000};
    std::atomic<uint64_t> centre{100000000};
    std::atomic<int> bits{8}, pairs{500};
    std::atomic<int> silent{0}, junk{0}, gap{0}, dropAll{0}, connections{0};
    std::vector<std::thread> clients;   // every receiver has its own thread, as a sender with several receivers has

    bool start() {
        netInit();
        ls = socket(AF_INET, SOCK_STREAM, 0);
        int one = 1;
        setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, (const char*)&one, sizeof one);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (bind(ls, (sockaddr*)&a, sizeof a) != 0 || listen(ls, 4) != 0) return false;
        socklen_t len = sizeof a;
        getsockname(ls, (sockaddr*)&a, &len);
        port = ntohs(a.sin_port);
        sockSetNonBlocking(ls, true);
        th = std::thread([this] { loop(); });
        return true;
    }
    void stop() { run = false; if (th.joinable()) th.join(); for (auto& t : clients) t.join(); clients.clear(); if (ls != kBadSock) sockClose(ls); ls = kBadSock; }
    std::string addr() const { return "127.0.0.1:" + std::to_string(port); }

    void serve(sock_t c) {
        uint32_t seq = 7;
        const int drop0 = dropAll;
        while (run) {
            if (dropAll != drop0) return;
            if (sockPeekClosed(c) == 0) return;   // the receiver left (a send goes on working for a while after that)
            if (junk.load()) { const std::string j(400, 'x'); if (!sockSendAll(c, j.data(), j.size())) return; }
            else if (!silent.load()) {
                if (gap.exchange(0)) seq += 3;
                const std::string p = packet(seq++, rate, bw, centre, bits, pairs);
                // in two parts now and then: a packet does not arrive in one piece
                const size_t cut = (seq % 5 == 0) ? 20 : p.size();
                if (!sockSendAll(c, p.data(), cut)) return;
                if (cut < p.size() && !sockSendAll(c, p.data() + cut, p.size() - cut)) return;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    }
    void loop() {
        while (run) {
            sock_t c = accept(ls, nullptr, nullptr);
            if (c == kBadSock) { std::this_thread::sleep_for(std::chrono::milliseconds(5)); continue; }
            sockSetNonBlocking(c, false);
            connections++;
            clients.emplace_back([this, c] {
                serve(c);
                sockShutdown(c);
                sockClose(c);
            });
        }
    }
};

// n samples that arrive from now on (what is in the ring is thrown away first)
static bool fresh(IqRing& ring, std::vector<cf32>& buf, size_t n) {
    buf.resize(1 << 16);
    while (ring.read(buf.data(), buf.size())) {}
    buf.resize(n);
    size_t got = 0;
    for (int i = 0; i < 600 && got < n; i++) { got += ring.read(buf.data() + got, n - got); if (got < n) std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
    return got == n;
}
static bool allNear(const std::vector<cf32>& b, float re, float im, float tol) {
    for (auto& x : b) if (std::fabs(x.real() - re) > tol || std::fabs(x.imag() - im) > tol) return false;
    return !b.empty();
}

static void headerTests() {
    native::IqStreamHeader h;
    std::string p = packet(41, 200000, 150000, 0x0123456789ABull, 8, 2000);
    CHECK(native::iqStreamDecodeHeader((const unsigned char*)p.data(), h));
    CHECK(h.size == 4040 && h.seq == 41 && h.rateHz == 200000 && h.bandwidthHz == 150000 && h.centreHz == (double)0x0123456789ABull);
    CHECK(h.bits == 8 && h.payloadAt == 40 && h.samples == 2000 && h.timeNs == 1700000000000000000ull + 41000000ull);
    p = packet(1, 2048000, 1536000, 10368000000ull, 16, 20000);   // above 4.29 GHz: the upper bits count
    CHECK(native::iqStreamDecodeHeader((const unsigned char*)p.data(), h) && h.bits == 16 && h.payloadAt == 36 && h.samples == 20000 && h.centreHz == 10368e6);
    p = packet(1, 48000, 25000, 147325000, 32, 3);
    CHECK(native::iqStreamDecodeHeader((const unsigned char*)p.data(), h) && h.bits == 32 && h.samples == 3 && h.size == 60);
    // not a header: another sample type, no rate, a size that is not whole pairs, shorter than a header, more pairs than a packet has
    auto bad = [&](size_t at, uint32_t v) { std::string q = p; for (int b = 0; b < 4; b++) q[at + b] = (char)(v >> (8 * b) & 255); return !native::iqStreamDecodeHeader((const unsigned char*)q.data(), h); };
    CHECK(bad(32, 0x20018) && bad(32, 0) && bad(8, 0) && bad(0, 61) && bad(0, 20) && bad(0, 36 + 8 * 20001));
    CHECK(!bad(0, 36));   // no samples: a packet all the same
    // random bytes never pass with more than a packet may hold
    std::mt19937 rng(5);
    for (int i = 0; i < 200000; i++) {
        unsigned char x[36];
        for (auto& c : x) c = (unsigned char)rng();
        if (i & 1) x[32] = (unsigned char)(8 << (rng() % 3));
        if (native::iqStreamDecodeHeader(x, h)) CHECK(h.samples <= 20000 && h.payloadAt + (size_t)h.samples * h.bits / 4 == h.size);
    }
}

// The same packets as UDP datagrams to a port of this computer
struct UdpFake {
    sock_t s = kBadSock;
    std::thread th;
    std::atomic<bool> run{true};
    std::atomic<uint32_t> rate{200000};
    std::atomic<uint64_t> centre{100000000};
    std::atomic<int> bits{8}, silent{0}, gap{0}, junk{0}, junkOnly{0}, twice{0}, back{0};
    sockaddr_in to{};

    void put(const std::string& p) { sendto(s, p.data(), (int)p.size(), 0, (const sockaddr*)&to, sizeof to); }
    void start(int port) {
        netInit();
        s = socket(AF_INET, SOCK_DGRAM, 0);
        to.sin_family = AF_INET;
        to.sin_port = htons((uint16_t)port);
        to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        th = std::thread([this] {
            uint32_t seq = 7;
            while (run) {
                if (junkOnly.load()) put(std::string(300, 'x'));
                else if (!silent.load()) {
                    if (junk.exchange(0)) put(std::string(300, 'x'));
                    if (gap.exchange(0)) seq += 3;
                    if (back.exchange(0)) seq -= 50;   // the sender counts from an earlier number again
                    const std::string p = packet(seq, rate, 150000, centre, bits, 500);
                    put(p);
                    if (twice.exchange(0)) put(p);
                    seq++;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
        });
    }
    void stop() { run = false; if (th.joinable()) th.join(); if (s != kBadSock) sockClose(s); s = kBadSock; }
};

static sock_t udpBound(int port) {   // port 0: any free one
    netInit();
    const sock_t s = socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(s, (const sockaddr*)&a, sizeof a) != 0) { sockClose(s); return kBadSock; }
    return s;
}

static void udpTests() {
    // the list: its own type, listening on every interface unless told otherwise
    NetRadio nr;
    nr.type = NetRadio::IqStreamUdp;
    nr.host = netRadioDefaultHost(NetRadio::IqStreamUdp);
    CHECK(nr.host == "0.0.0.0" && netRadioDefaultPort(NetRadio::IqStreamUdp) == 12000 && std::string(netRadioTypeName(NetRadio::IqStreamUdp)) == "IQ stream (UDP)");
    CHECK(netRadiosToString({nr}) == "iqstreamudp,0.0.0.0,0" && netRadiosFromString("iqstreamudp,0.0.0.0,0").size() == 1 && netRadiosFromString("iqstreamudp,0.0.0.0,0")[0] == nr);
    CHECK(netRadioDevices({nr}).size() == 1 && netRadioDevices({nr})[0].nativeArgs == "udp:0.0.0.0:12000");

    // a free port of this computer
    int port = 0;
    {
        const sock_t s = udpBound(0);
        sockaddr_in a{};
        socklen_t len = sizeof a;
        getsockname(s, (sockaddr*)&a, &len);
        port = ntohs(a.sin_port);
        sockClose(s);
    }
    nr.host = "127.0.0.1";
    nr.port = port;
    std::string err;
    CHECK(probeNetRadio(nr, 500, err));
    const auto devs = netRadioDevices({nr});
    CHECK(devs.size() == 1);
    if (devs.empty()) return;
    const DeviceInfo d = devs[0];
    const std::string addr = "udp:127.0.0.1:" + std::to_string(port);
    CHECK(d.kind == DeviceInfo::Native && d.board == "iqstream" && d.nativeArgs == addr && d.name == netRadioDeviceName(nr) && d.name.find("UDP") != std::string::npos && d.tunesAtDial());

    native::iqStreamSetFirstPacketMsForTest(400);
    IqStreamState st;
    std::vector<cf32> buf;
    TuneSettings t;
    t.sampleRate = 0;
    t.gainDb = 0;
    // nobody sends: told so, and the port is free again
    {
        auto src = makeNativeSource(d);
        IqRing ring(1u << 18);
        err.clear();
        CHECK(!src->start(t, ring, err) && err.find("got nothing") != std::string::npos);
        src->stop();
        UdpFake j;
        j.junkOnly = 1;
        j.start(port);
        err.clear();
        CHECK(!src->start(t, ring, err) && err.find("none is a packet") != std::string::npos);
        src->stop();
        j.stop();
    }
    UdpFake a, b;
    a.start(port);
    {
        auto src = makeNativeSource(d);
        IqRing ring(1u << 20);
        err.clear();
        CHECK(src->start(t, ring, err));
        if (!err.empty()) fprintf(stderr, "udp start: %s%c", err.c_str(), 10);
        CHECK(std::fabs(src->sampleRate() - 200000) < 0.5);
        CHECK(fresh(ring, buf, 4000) && allNear(buf, 0.25f, -0.5f, 1e-6f));
        CHECK(iqStreamState(addr, st) && st.centreHz == 100e6 && st.rateHz == 200000 && st.bits == 8 && st.factor == 1 && st.lostSamples == 0);
        CHECK(eventually([&] { return iqStreamState(addr, st) && st.mbitPerSec > 0; }));
        // the port is taken while the stream runs
        std::string e2;
        CHECK(!probeNetRadio(nr, 500, e2) && e2.find("cannot listen") != std::string::npos);
        // the other sample types, a retune of the sender
        a.bits = 16;
        CHECK(eventually([&] { return iqStreamState(addr, st) && st.bits == 16; }));
        CHECK(fresh(ring, buf, 4000) && allNear(buf, 0.25f, -0.5f, 1e-6f));
        a.bits = 32;
        CHECK(eventually([&] { return iqStreamState(addr, st) && st.bits == 32; }));
        CHECK(fresh(ring, buf, 4000) && allNear(buf, 0.25f, -0.5f, 1e-6f));
        a.centre = 10368000000ull;
        CHECK(eventually([&] { return iqStreamState(addr, st) && st.centreHz == 10368e6; }));
        // a datagram that is not a packet and one that comes twice: left out, nothing counted as lost
        a.junk = 1; a.twice = 1;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        CHECK(fresh(ring, buf, 4000) && allNear(buf, 0.25f, -0.5f, 1e-6f));
        CHECK(iqStreamState(addr, st) && st.lostSamples == 0);
        // three datagrams lost on the way
        a.gap = 1;
        CHECK(eventually([&] { return iqStreamState(addr, st) && st.lostSamples == 1500; }));
        // the sender counts from an earlier number again: the stream goes on after a few packets, nothing more counted as lost
        a.back = 1;
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        CHECK(fresh(ring, buf, 4000) && iqStreamState(addr, st) && st.lostSamples == 1500);
        // a second sender on the same port is not mixed in while the first one sends, and is taken when the first is silent
        b.centre = 433000000;
        b.start(port);
        std::this_thread::sleep_for(std::chrono::milliseconds(400));
        CHECK(iqStreamState(addr, st) && st.centreHz == 10368e6);
        a.silent = 1;
        CHECK(eventually([&] { return iqStreamState(addr, st) && st.centreHz == 433e6; }));
        CHECK(fresh(ring, buf, 4000) && allNear(buf, 0.25f, -0.5f, 1e-6f));
        // the sender changes its sample rate: the stream is opened again at the new rate
        b.rate = 48000;
        CHECK(eventually([&] { return iqStreamState(addr, st) && st.rateHz == 48000 && std::fabs(src->sampleRate() - 48000) < 0.5; }));
        CHECK(fresh(ring, buf, 4000) && allNear(buf, 0.25f, -0.5f, 1e-6f));
        src->stop();
        CHECK(!iqStreamState(addr, st));
        CHECK(probeNetRadio(nr, 500, e2));   // the port is free again
    }
    a.stop(); b.stop();
    // the port belongs to another program
    {
        const sock_t held = udpBound(port);
        CHECK(held != kBadSock);
        auto src = makeNativeSource(d);
        IqRing ring(1u << 18);
        err.clear();
        CHECK(!src->start(t, ring, err) && err.find("cannot listen") != std::string::npos);
        sockClose(held);
    }
    // not an address
    {
        DeviceInfo x = d;
        x.nativeArgs = "udp:nowhere:5";
        auto src = makeNativeSource(x);
        IqRing ring(1u << 18);
        err.clear();
        CHECK(!src->start(t, ring, err) && err.find("bad address") != std::string::npos);
    }
}

// A stream without a header: `pairs` times I = 0.25, Q = -0.5 as the sample type says (unsigned bytes cannot say them exactly: 159 and 64)
static std::string rawPairs(int type, int pairs) {
    std::string one;
    const auto f32 = [&](float v, bool be) { unsigned char b[4]; std::memcpy(b, &v, 4); for (int i = 0; i < 4; i++) one += (char)b[be ? 3 - i : i]; };
    const auto i16 = [&](int v, bool be) { const char lo = (char)(v & 255), hi = (char)(v >> 8 & 255); one += be ? hi : lo; one += be ? lo : hi; };
    switch (type) {
    case IqStreamRaw::Cu8: one += (char)159; one += (char)64; break;
    case IqStreamRaw::Cs8: one += (char)32; one += (char)-64; break;
    case IqStreamRaw::Cs16: i16(8192, false); i16(-16384, false); break;
    case IqStreamRaw::Cs16be: i16(8192, true); i16(-16384, true); break;
    case IqStreamRaw::Cf32: f32(0.25f, false); f32(-0.5f, false); break;
    default: f32(0.25f, true); f32(-0.5f, true); break;
    }
    std::string s;
    for (int i = 0; i < pairs; i++) s += one;
    return s;
}

// A sender of bare samples over TCP: `prefix` bytes of something else first, then pairs in pieces that do not end on a pair
struct RawTcp {
    sock_t ls = kBadSock;
    int port = 0;
    std::thread th;
    std::atomic<bool> run{true};
    std::atomic<int> type{IqStreamRaw::Cs16}, prefix{0}, connections{0};

    bool start() {
        netInit();
        ls = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (bind(ls, (sockaddr*)&a, sizeof a) != 0 || listen(ls, 4) != 0) return false;
        socklen_t len = sizeof a;
        getsockname(ls, (sockaddr*)&a, &len);
        port = ntohs(a.sin_port);
        sockSetNonBlocking(ls, true);
        th = std::thread([this] {
            while (run) {
                sock_t c = accept(ls, nullptr, nullptr);
                if (c == kBadSock) { std::this_thread::sleep_for(std::chrono::milliseconds(5)); continue; }
                sockSetNonBlocking(c, false);
                connections++;
                const std::string data = std::string((size_t)prefix.load(), (char)0x7F) + rawPairs(type, 4000);
                size_t at = 0;
                while (run && sockPeekClosed(c) != 0) {
                    const size_t n = std::min<size_t>(1001, data.size() - at);   // 1001: not a whole number of pairs
                    if (!sockSendAll(c, data.data() + at, n)) break;
                    at += n;
                    if (at == data.size()) at = (size_t)prefix.load();   // (only the connection starts with the prefix)
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
                sockShutdown(c);
                sockClose(c);
            }
        });
        return true;
    }
    void stop() { run = false; if (th.joinable()) th.join(); if (ls != kBadSock) sockClose(ls); ls = kBadSock; }
};

static void rawTests() {
    // what the samples are, as text
    IqStreamRaw r;
    std::string err;
    CHECK(iqStreamRawParse("cs16,rate=2000000,skip=12", r, err) && r.type == IqStreamRaw::Cs16 && r.rateHz == 2e6 && r.skip == 12);
    CHECK(iqStreamRawText(r) == "cs16,rate=2000000,skip=12");
    CHECK(iqStreamRawParse("rate=48000,cf32be", r, err) && r.type == IqStreamRaw::Cf32be && r.skip == 0 && iqStreamRawText(r) == "cf32be,rate=48000");
    CHECK(!iqStreamRawParse("cs24,rate=48000", r, err) && err.find("unknown sample type") != std::string::npos);
    CHECK(!iqStreamRawParse("rate=48000", r, err) && err.find("no sample type") != std::string::npos);
    CHECK(!iqStreamRawParse("cu8", r, err) && err.find("sample rate") != std::string::npos);
    CHECK(!iqStreamRawParse("cu8,rate=500", r, err) && !iqStreamRawParse("cu8,rate=48000,skip=-1", r, err) && !iqStreamRawParse("cu8,rate=48000,skip=70000", r, err));
    CHECK(r.type == IqStreamRaw::Cf32be);   // a text that cannot be used leaves the result alone
    CHECK(iqStreamRawBits(IqStreamRaw::Cu8) == 8 && iqStreamRawBits(IqStreamRaw::Cs8) == 8 && iqStreamRawBits(IqStreamRaw::Cs16) == 16 && iqStreamRawBits(IqStreamRaw::Cs16be) == 16 &&
          iqStreamRawBits(IqStreamRaw::Cf32) == 32 && iqStreamRawBits(IqStreamRaw::Cf32be) == 32);

    RawTcp srv;
    CHECK(srv.start());
    NetRadio nr;
    nr.type = NetRadio::IqStream;
    nr.host = "127.0.0.1";
    nr.port = srv.port;
    // the list keeps what the samples are, and the test of the connection says when it cannot be used
    nr.remote = "cs16,rate=250000,skip=7";
    const std::string text = "iqstream,127.0.0.1," + std::to_string(srv.port) + ",cs16,rate=250000,skip=7";
    CHECK(netRadiosToString({nr}) == text && netRadiosFromString(text).size() == 1 && netRadiosFromString(text)[0] == nr);
    NetRadio bad = nr;
    bad.remote = "cs24,rate=250000";
    CHECK(!probeNetRadio(bad, 1000, err) && err.find("unknown sample type") != std::string::npos);
    CHECK(srv.connections == 0);
    {
        const auto dv = netRadioDevices({bad});
        CHECK(dv.size() == 1);
        if (!dv.empty()) {
            auto src = makeNativeSource(dv[0]);
            IqRing ring(1u << 18);
            TuneSettings t;
            err.clear();
            CHECK(!src->start(t, ring, err) && err.find("unknown sample type") != std::string::npos);
        }
    }
    CHECK(probeNetRadio(nr, 2000, err));

    std::vector<cf32> buf;
    IqStreamState st;
    // every sample type over TCP; the unsigned bytes with seven bytes of something else in front of the connection
    for (int type = 0; type < IqStreamRaw::TypeCount; type++) {
        IqStreamRaw w;
        w.type = (IqStreamRaw::Type)type;
        w.rateHz = 250000;
        w.skip = type == IqStreamRaw::Cu8 ? 7 : 0;
        srv.type = type; srv.prefix = w.skip;
        nr.remote = iqStreamRawText(w);
        const auto dv = netRadioDevices({nr});
        CHECK(dv.size() == 1);
        if (dv.empty()) continue;
        const DeviceInfo d = dv[0];
        CHECK(d.board == "iqstream" && d.nativeArgs == "127.0.0.1:" + std::to_string(srv.port) + "|" + nr.remote && d.name.find(iqStreamRawTypeKey(type)) != std::string::npos && d.name == netRadioDeviceName(nr));
        auto src = makeNativeSource(d);
        IqRing ring(1u << 20);
        TuneSettings t;
        t.centerHz = 433e6;
        t.sampleRate = 0;
        t.gainDb = 0;
        err.clear();
        CHECK(src->start(t, ring, err) && err.empty());
        CHECK(std::fabs(src->sampleRate() - 250000) < 0.5);
        const float tol = type == IqStreamRaw::Cu8 ? 0.004f : 1e-6f;
        CHECK(fresh(ring, buf, 9000) && allNear(buf, 0.25f, -0.5f, tol));
        if (!allNear(buf, 0.25f, -0.5f, tol)) fprintf(stderr, "  type %s: %g %g\n", iqStreamRawTypeKey(type), buf[0].real(), buf[0].imag());
        // the stream does not say where it is: it is where the receiver was set to, and a retune moves it without a note
        CHECK(iqStreamState(d.nativeArgs, st) && st.running && !st.header && st.centreHz == 433e6 && st.rateHz == 250000 && st.bits == iqStreamRawBits(type) && st.factor == 1 && st.lostSamples == 0);
        t.centerHz = 434e6; t.gainDb = 20;
        err.clear();
        CHECK(src->retune(t, err) && err.empty());
        CHECK(iqStreamState(d.nativeArgs, st) && st.centreHz == 434e6);
        CHECK(fresh(ring, buf, 9000) && allNear(buf, 2.5f, -5.f, tol * 10));
        CHECK(eventually([&] { return iqStreamState(d.nativeArgs, st) && st.mbitPerSec > 0; }));
        src->stop();
        CHECK(!iqStreamState(d.nativeArgs, st));
    }
    // a narrow one for a receiver that asks for more
    {
        srv.type = IqStreamRaw::Cs8; srv.prefix = 0;
        nr.remote = "cs8,rate=25000";
        const DeviceInfo d = netRadioDevices({nr})[0];
        auto src = makeNativeSource(d);
        IqRing ring(1u << 20);
        TuneSettings t;
        t.sampleRate = 240000;
        t.gainDb = 0;
        err.clear();
        CHECK(src->start(t, ring, err));
        CHECK(std::fabs(src->sampleRate() - 250000) < 0.5 && iqStreamState(d.nativeArgs, st) && st.factor == 10 && st.rateHz == 25000);
        CHECK(fresh(ring, buf, 60000));
        buf.erase(buf.begin(), buf.begin() + 20000);
        CHECK(allNear(buf, 0.25f, -0.5f, 0.01f));
        src->stop();
    }
    srv.stop();

    // over UDP: every datagram is whole pairs after twelve bytes of something else; a byte too many at the end is left out
    {
        const sock_t probe = udpBound(0);
        sockaddr_in a{};
        socklen_t len = sizeof a;
        getsockname(probe, (sockaddr*)&a, &len);
        const int port = ntohs(a.sin_port);
        sockClose(probe);
        NetRadio un;
        un.type = NetRadio::IqStreamUdp;
        un.host = "127.0.0.1";
        un.port = port;
        un.remote = "cs16be,rate=200000,skip=12";
        CHECK(probeNetRadio(un, 1000, err));
        const DeviceInfo d = netRadioDevices({un})[0];
        CHECK(d.nativeArgs == "udp:127.0.0.1:" + std::to_string(port) + "|" + un.remote);
        auto src = makeNativeSource(d);
        IqRing ring(1u << 20);
        TuneSettings t;
        t.centerHz = 145e6;
        t.sampleRate = 0;
        t.gainDb = 0;
        err.clear();
        CHECK(src->start(t, ring, err) && err.empty());   // nobody sends yet: nothing to wait for
        CHECK(iqStreamState(d.nativeArgs, st) && !st.header && st.rateHz == 200000 && st.bits == 16 && st.centreHz == 145e6 && st.mbitPerSec == 0);
        std::atomic<bool> run{true};
        std::thread tx([&] {
            netInit();
            const sock_t s = socket(AF_INET, SOCK_DGRAM, 0);
            sockaddr_in to{};
            to.sin_family = AF_INET;
            to.sin_port = htons((uint16_t)port);
            to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            const std::string dg = std::string(12, (char)0x55) + rawPairs(IqStreamRaw::Cs16be, 500) + "x";
            const std::string small(5, 'y');   // shorter than what is left out
            while (run) {
                sendto(s, dg.data(), (int)dg.size(), 0, (const sockaddr*)&to, sizeof to);
                sendto(s, small.data(), (int)small.size(), 0, (const sockaddr*)&to, sizeof to);
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
            sockClose(s);
        });
        CHECK(fresh(ring, buf, 6000) && allNear(buf, 0.25f, -0.5f, 1e-6f));
        CHECK(eventually([&] { return iqStreamState(d.nativeArgs, st) && st.mbitPerSec > 0; }));
        src->stop();
        run = false;
        tx.join();
    }
}

int main() {
#ifndef _WIN32
    signal(SIGPIPE, SIG_IGN);
#endif
    headerTests();

    // the network radio list
    NetRadio nr;
    nr.type = NetRadio::IqStream;
    nr.host = "127.0.0.1";
    CHECK(netRadioDefaultPort(NetRadio::IqStream) == 12000 && std::string(netRadioTypeName(NetRadio::IqStream)) == "IQ stream");
    CHECK(netRadiosToString({nr}) == "iqstream,127.0.0.1,0" && netRadiosFromString("iqstream,127.0.0.1,0").size() == 1 && netRadiosFromString("iqstream,127.0.0.1,0")[0] == nr);

    Fake srv;
    CHECK(srv.start());
    nr.port = srv.port;
    std::string err;
    CHECK(probeNetRadio(nr, 2000, err));
    const auto devs = netRadioDevices({nr});
    CHECK(devs.size() == 1);
    if (devs.empty()) { srv.stop(); return 1; }
    const DeviceInfo d = devs[0];
    CHECK(d.kind == DeviceInfo::Native && d.board == "iqstream" && d.nativeArgs == srv.addr() && d.name == netRadioDeviceName(nr) && d.tunesAtDial());
    CHECK(d.gainMinDb == 0 && d.gainMaxDb == 140 && d.minFreqHz == 0);
    CHECK(d.gainIsDigital() && !DeviceInfo().gainIsDigital());   // no auto gain on a stream
    IqStreamState st;
    CHECK(!iqStreamState(srv.addr(), st));   // not running yet

    // 8-bit, at the stream's own rate; the frequency asked for is not the stream's
    std::vector<cf32> buf;
    {
        auto src = makeNativeSource(d);
        CHECK(src != nullptr);
        IqRing ring(1u << 20);
        TuneSettings t;
        t.centerHz = 433e6;
        t.sampleRate = 0;   // what the stream has
        t.gainDb = 0;
        err.clear();
        CHECK(src->start(t, ring, err));
        if (!err.empty()) fprintf(stderr, "start: %s\n", err.c_str());
        CHECK(std::fabs(src->sampleRate() - 200000) < 0.5);
        CHECK(fresh(ring, buf, 4000) && allNear(buf, 0.25f, -0.5f, 1e-6f));
        CHECK(iqStreamState(srv.addr(), st) && st.running && st.centreHz == 100e6 && st.rateHz == 200000 && st.bandwidthHz == 150000 && st.bits == 8 && st.factor == 1 && st.lostSamples == 0);
        CHECK(eventually([&] { return iqStreamState(srv.addr(), st) && st.mbitPerSec > 0; }));
        // a retune elsewhere: refused with a note, the stream goes on
        err.clear();
        CHECK(src->retune(t, err) && err.find("100.000000 MHz") != std::string::npos);
        // the gain: 20 dB is ten times
        t.gainDb = 20; t.centerHz = 100e6;
        err.clear();
        CHECK(src->retune(t, err) && err.empty());
        CHECK(fresh(ring, buf, 4000) && allNear(buf, 2.5f, -5.f, 1e-5f));
        t.gainDb = 0;
        CHECK(src->retune(t, err));
        // half floats, then floats, without a new connection
        const uint64_t ch0 = st.change;
        srv.bits = 16;
        CHECK(eventually([&] { return iqStreamState(srv.addr(), st) && st.bits == 16; }));
        CHECK(fresh(ring, buf, 4000) && allNear(buf, 0.25f, -0.5f, 1e-6f));
        srv.bits = 32;
        CHECK(eventually([&] { return iqStreamState(srv.addr(), st) && st.bits == 32; }));
        CHECK(fresh(ring, buf, 4000) && allNear(buf, 0.25f, -0.5f, 1e-6f));
        CHECK(st.change > ch0);
        // the sender retunes (above 4.29 GHz): the state follows, and the change is counted
        const uint64_t ch1 = st.change;
        srv.centre = 10368000000ull;
        CHECK(eventually([&] { return iqStreamState(srv.addr(), st) && st.centreHz == 10368e6; }) && st.change > ch1);
        CHECK(srv.connections == 2);   // the probe and this one
        // three packets left out: counted as lost samples, in the ring's count too
        const uint64_t lost0 = ring.lostAtSource();
        srv.gap = 1;
        CHECK(eventually([&] { return iqStreamState(srv.addr(), st) && st.lostSamples == 1500; }));
        CHECK(ring.lostAtSource() - lost0 == 1500);
        // the sender closes the connection: connected to again, the samples go on
        const int c0 = srv.connections;
        srv.dropAll++;
        CHECK(eventually([&] { return srv.connections > c0 && iqStreamState(srv.addr(), st); }));
        CHECK(fresh(ring, buf, 4000) && allNear(buf, 0.25f, -0.5f, 1e-6f));
        // the sender changes its sample rate: the stream is opened again and runs at the new rate
        srv.rate = 48000;
        CHECK(eventually([&] { return iqStreamState(srv.addr(), st) && st.rateHz == 48000; }));
        CHECK(eventually([&] { return std::fabs(src->sampleRate() - 48000) < 0.5; }));
        CHECK(fresh(ring, buf, 4000) && allNear(buf, 0.25f, -0.5f, 1e-6f));
        // a silent sender (its squelch) is waited for, not connected to again
        const int c1 = srv.connections;
        srv.silent = 1;
        std::this_thread::sleep_for(std::chrono::milliseconds(700));
        CHECK(srv.connections == c1 && iqStreamState(srv.addr(), st));
        srv.silent = 0;
        CHECK(fresh(ring, buf, 4000));
        src->stop();
        CHECK(!iqStreamState(srv.addr(), st));
        srv.rate = 200000; srv.centre = 100000000; srv.bits = 8;
    }

    // a narrow stream for a receiver that asks for more: a whole multiple of the stream's rate, the level kept
    {
        srv.rate = 25000; srv.bw = 12500;
        auto src = makeNativeSource(d);
        IqRing ring(1u << 20);
        TuneSettings t;
        t.sampleRate = 240000;
        t.gainDb = 0;
        err.clear();
        CHECK(src->start(t, ring, err));
        CHECK(std::fabs(src->sampleRate() - 250000) < 0.5);
        CHECK(iqStreamState(srv.addr(), st) && st.factor == 10 && st.rateHz == 25000);
        CHECK(fresh(ring, buf, 60000));
        buf.erase(buf.begin(), buf.begin() + 20000);   // (the filter's start)
        CHECK(allNear(buf, 0.25f, -0.5f, 0.01f));
        // a gap counts in the receiver's samples
        const uint64_t lost0 = ring.lostAtSource();
        srv.gap = 1;
        CHECK(eventually([&] { return ring.lostAtSource() - lost0 == 15000; }));
        src->stop();
        // too far apart
        t.sampleRate = 25000.0 * 600;
        err.clear();
        CHECK(!src->start(t, ring, err) && err.find("too far apart") != std::string::npos);
        src->stop();
        srv.rate = 200000; srv.bw = 150000;
    }

    // the engine: its receivers run at the stream's rate, and after the sender changed it a retune starts them again at the new one
    {
        Engine e;
        e.setStandard(7);   // FM
        FileOptions fo;
        TuneSettings t;
        t.centerHz = 100e6;
        t.sampleRate = 200000;
        CHECK(e.start(d, t, fo));
        CHECK(std::fabs(e.radioRate() - 200000) < 0.5);
        srv.rate = 250000;
        CHECK(eventually([&] { return iqStreamState(srv.addr(), st) && st.rateHz == 250000; }));
        CHECK(std::fabs(e.radioRate() - 200000) < 0.5);   // not yet: the app sees the state and retunes
        // (the app retunes every frame until the rates agree: the stream says its new rate a moment before the source has it)
        CHECK(eventually([&] { e.retune(t); return e.running() && std::fabs(e.radioRate() - 250000) < 0.5; }, 2000));
        CHECK(iqStreamState(srv.addr(), st) && st.rateHz == 250000);
        e.stop();
        srv.rate = 200000;
    }

    // at the start: something that is not the stream, a sender that says nothing, nobody there. Told at once, no second try
    native::iqStreamSetFirstPacketMsForTest(400);
    {
        auto src = makeNativeSource(d);
        IqRing ring(1u << 18);
        TuneSettings t;
        t.sampleRate = 0;
        srv.junk = 1;
        int c0 = srv.connections;
        err.clear();
        CHECK(!src->start(t, ring, err) && err.find("not an IQ stream") != std::string::npos);
        src->stop();
        srv.junk = 0; srv.silent = 1;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        CHECK(srv.connections == c0 + 1);
        c0 = srv.connections;
        err.clear();
        const auto t0 = std::chrono::steady_clock::now();
        CHECK(!src->start(t, ring, err) && err.find("sent no samples") != std::string::npos);
        CHECK(std::chrono::steady_clock::now() - t0 < std::chrono::seconds(3));
        src->stop();
        CHECK(srv.connections == c0 + 1);
        srv.silent = 0;
    }
    srv.stop();
    {
        auto src = makeNativeSource(d);
        IqRing ring(1u << 18);
        TuneSettings t;
        err.clear();
        CHECK(!src->start(t, ring, err) && err.find("IQ stream") != std::string::npos);
        std::string e2;
        CHECK(!probeNetRadio(nr, 500, e2) && !e2.empty());
    }
    // a bad address
    {
        DeviceInfo b = d;
        b.nativeArgs = "nowhere";
        auto src = makeNativeSource(b);
        IqRing ring(1u << 18);
        TuneSettings t;
        err.clear();
        CHECK(!src->start(t, ring, err) && err.find("bad address") != std::string::npos);
    }

    udpTests();
    rawTests();

    if (fails) { fprintf(stderr, "iqstream: %d FAILED\n", fails); return 1; }
    printf("iqstream OK\n");
    return 0;
}
