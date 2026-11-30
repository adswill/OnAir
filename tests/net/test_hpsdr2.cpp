// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// OpenHPSDR Protocol 2 client (source_hpsdr2.cpp) against a fake radio on 127.0.0.1: discovery, the packet bytes, 24-bit IQ unpacking,
// the tone the stream carries and a sequence gap.
#include "../../core/src/source/native_common.h"
#include "../../core/src/net/netcompat.h"
#include "dect2/net/netradio.h"
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <thread>
using namespace dect2;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

static sock_t bindUdp(int& port) {
    netInit();
    const sock_t s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = htons((uint16_t)port);
    if (bind(s, (const sockaddr*)&a, sizeof a) != 0) { sockClose(s); return kBadSock; }
    socklen_t l = sizeof a;
    getsockname(s, (sockaddr*)&a, &l);
    port = ntohs(a.sin_port);
#ifdef _WIN32
    const DWORD tv = 50;   // Windows takes milliseconds as a DWORD; a timeval there reads as 0 = block forever
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&tv, sizeof tv);
#else
    timeval tv{0, 50000};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&tv, sizeof tv);
#endif
    return s;
}

// A radio on the fixed Protocol 2 ports: 1024 discovery and General packet, 1025 DDC specific, 1027 high priority from the PC.
struct FakeP2 {
    int base = 0;
    std::atomic<bool> stop{false};
    std::atomic<int> rateKhz{0};
    std::atomic<uint32_t> phase{0};
    std::atomic<int> att{-1};
    std::atomic<int> highPackets{0};
    std::atomic<bool> running{false};   // the run bit of the last high priority packet from the PC
    std::atomic<int> ddcPort{0}, statusPort{0};
    std::thread th, sender;
    sock_t sb = kBadSock, sd = kBadSock, sh = kBadSock, tx = kBadSock;
    bool start() {   // the real fixed ports: 1024 discovery + General, 1025 DDC specific, 1027 high priority
        int p = 1024, p1 = 1025, p3 = 1027, z = 0;
        sb = bindUdp(p);
        sd = bindUdp(p1);
        sh = bindUdp(p3);
        tx = bindUdp(z);
        if (sb == kBadSock || sd == kBadSock || sh == kBadSock || tx == kBadSock) return false;
        base = 1024;
        th = std::thread([this] { control(); });
        sender = std::thread([this] { send(); });
        return true;
    }
    // control: discovery, General, DDC specific and high priority packets from the PC; never sends samples itself
    void control() {
        unsigned char b[2048];
        while (!stop) {
            sockaddr_in from{};
            socklen_t fl = sizeof from;
            long long n = recvfrom(sb, (char*)b, sizeof b, 0, (sockaddr*)&from, &fl);
            if (n >= 60 && b[4] == 0x02) {   // discovery: Orion MkII, protocol 4.1, firmware 23, two ADCs
                unsigned char r[60] = {};
                r[4] = 0x02; r[5] = 0x00; r[6] = 0x1C; r[7] = 0xC0; r[8] = 0xA2; r[9] = 0x12; r[10] = 0x34; r[11] = 5; r[12] = 41; r[13] = 23; r[20] = 2;
                sockSendTo(tx, r, sizeof r, from);
            } else if (n >= 60 && b[4] == 0) {
                statusPort = b[11] << 8 | b[12];
                ddcPort = b[17] << 8 | b[18];
            }
            n = recvfrom(sd, (char*)b, sizeof b, 0, (sockaddr*)&from, &fl);
            if (n == 1444) rateKhz = b[18] << 8 | b[19];
            n = recvfrom(sh, (char*)b, sizeof b, 0, (sockaddr*)&from, &fl);
            if (n == 1444) {
                running = (b[4] & 1) != 0;
                phase = (uint32_t)b[9] << 24 | (uint32_t)b[10] << 16 | (uint32_t)b[11] << 8 | b[12];
                att = b[1443];
                highPackets++;
            }
        }
    }
    // sender: the samples are paced by elapsed time since the PC started the run, not by how many packets were asked for.
    // Each pass sends the packets that are due by now, so a late wake-up (Windows sleeps in ~15.6 ms steps on a loaded machine)
    // sends a few more packets and the rate still holds. Packet 5 is never sent (one packet of 238 samples is the gap).
    void send() {
        uint32_t seq = 0;
        double ph = 0;
        uint64_t sentPackets = 0;
        bool started = false;
        std::chrono::steady_clock::time_point t0{}, lastStatus{};
        while (!stop) {
            const int dp = ddcPort;
            if (!running || !dp || rateKhz <= 0) {
                started = false;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                continue;
            }
            const double rate = rateKhz * 1000.0;
            const auto now = std::chrono::steady_clock::now();
            if (!started) { t0 = now; lastStatus = now; sentPackets = 0; started = true; }
            const double due = std::chrono::duration<double>(now - t0).count() * rate / 238.0;
            sockaddr_in to{};
            to.sin_family = AF_INET;
            to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            to.sin_port = htons((uint16_t)dp);
            while ((double)sentPackets < due) {
                unsigned char p[1444] = {};
                if (seq == 5) seq++;   // lost on the way
                p[0] = seq >> 24; p[1] = seq >> 16; p[2] = seq >> 8; p[3] = (unsigned char)seq;
                p[12] = 0; p[13] = 24; p[14] = 238 >> 8; p[15] = 238 & 255;
                for (int i = 0; i < 238; i++) {
                    const int32_t re = (int32_t)(std::cos(ph) * 4000000), im = (int32_t)(std::sin(ph) * 4000000);
                    ph += 2 * M_PI * 10e3 / rate;
                    unsigned char* q = p + 16 + 6 * i;
                    q[0] = re >> 16; q[1] = re >> 8; q[2] = (unsigned char)re; q[3] = im >> 16; q[4] = im >> 8; q[5] = (unsigned char)im;
                }
                sockSendTo(tx, p, sizeof p, to);
                seq++; sentPackets++;
            }
            const int sp = statusPort;
            if (sp && now - lastStatus >= std::chrono::milliseconds(20)) {
                lastStatus = now;
                unsigned char st[60] = {};
                st[5] = 1;
                sockaddr_in t = to;
                t.sin_port = htons((uint16_t)sp);
                sockSendTo(tx, st, sizeof st, t);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
    void end() {
        stop = true;
        if (th.joinable()) th.join();
        if (sender.joinable()) sender.join();
        for (sock_t s : {sb, sd, sh, tx}) if (s != kBadSock) sockClose(s);
    }
};

static void testPackets() {
    const auto q = native::hpsdr2DiscoveryPacket();
    CHECK(q.size() == 60 && q[4] == 2 && q[0] == 0);
    unsigned char r[60] = {}; r[4] = 3; r[5] = 0; r[6] = 0x1C; r[7] = 0xC0; r[8] = 1; r[9] = 2; r[10] = 3; r[11] = 10; r[12] = 39; r[13] = 8; r[20] = 4;
    native::Hpsdr2Info i;
    CHECK(native::hpsdr2ParseDiscovery(r, 60, i) && i.busy && i.board == 10 && i.protocolVersion == 39 && i.firmware == 8 && i.adcs == 2 && i.mac[1] == 0x1C && i.mac[5] == 3);
    CHECK(std::string(native::hpsdr2BoardName(i.board)).find("Saturn") != std::string::npos);
    r[0] = 0xEF; r[1] = 0xFE;
    CHECK(!native::hpsdr2ParseDiscovery(r, 60, i));   // a Protocol 1 reply is not ours
    r[0] = r[1] = 0; r[4] = 9;
    CHECK(!native::hpsdr2ParseDiscovery(r, 60, i) && !native::hpsdr2ParseDiscovery(r, 5, i));
    // DDC specific: DDC0 enabled, 192 kHz, 24 bit
    const auto d = native::hpsdr2DdcSpecificPacket(7, 2, 1, 192);
    CHECK(d.size() == 1444 && d[3] == 7 && d[4] == 2 && d[7] == 1 && d[17] == 0 && d[18] == 0 && d[19] == 192 && d[22] == 24 && d[20] == 0 && d[21] == 0);
    // high priority: run bit, phase word of 7.1 MHz at a 122.88 MHz clock, attenuation
    const auto h = native::hpsdr2HighPriorityPacket(1, true, 7.1e6, 12);
    const uint32_t pw = (uint32_t)h[9] << 24 | (uint32_t)h[10] << 16 | (uint32_t)h[11] << 8 | h[12];
    CHECK(h.size() == 1444 && (h[4] & 1) && pw == (uint32_t)std::llround(7.1e6 * 4294967296.0 / 122.88e6) && h[1443] == 12);
    CHECK(!(native::hpsdr2HighPriorityPacket(1, false, 7.1e6, 99)[4] & 1) && native::hpsdr2HighPriorityPacket(1, true, 1e6, 99)[1443] == 31);
    const auto g = native::hpsdr2GeneralPacket(0, 1024, 40001, 40002);
    CHECK(g.size() == 60 && (g[5] << 8 | g[6]) == 1025 && (g[9] << 8 | g[10]) == 1027 && (g[11] << 8 | g[12]) == 40001 && (g[17] << 8 | g[18]) == 40002 && g[37] == 8);
    // 24 bit big endian, signed
    unsigned char p[16 + 12] = {0, 0, 1, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 24, 0, 2};
    unsigned char* s = p + 16;
    s[0] = 0x7F; s[1] = 0xFF; s[2] = 0xFF; s[3] = 0x80; s[4] = 0; s[5] = 0; s[6] = 0x40; s[7] = 0; s[8] = 0; s[9] = 0; s[10] = 0; s[11] = 1;
    uint32_t seq = 0;
    std::vector<cf32> v;
    CHECK(native::hpsdr2ParseIq(p, sizeof p, seq, v) && seq == 258 && v.size() == 2);
    if (v.size() == 2) CHECK(std::fabs(v[0].real() - 0.99999988f) < 1e-6 && v[0].imag() == -1.0f && v[1].real() == 0.5f && std::fabs(v[1].imag() - 1.0f / 8388608.0f) < 1e-12);
    CHECK(!native::hpsdr2ParseIq(p, 20, seq, v));   // cut short
    p[13] = 16;
    CHECK(!native::hpsdr2ParseIq(p, sizeof p, seq, v));   // not 24 bit
}

static void testStream() {
    FakeP2 fake;
    if (!fake.start()) { printf("hpsdr2: ports 1024/1025/1027 busy here, stream test skipped\n"); fake.end(); return; }
    NetRadio nr; nr.type = NetRadio::Hpsdr2; nr.host = "127.0.0.1"; nr.port = fake.base;
    std::string err;
    CHECK(probeNetRadio(nr, 1500, err));
    CHECK(std::string(netRadioTypeName(NetRadio::Hpsdr2)) == "ANAN / OpenHPSDR (Protocol 2)" && netRadioDefaultPort(NetRadio::Hpsdr2) == 1024);
    CHECK(netRadiosToString({nr}) == "hpsdr2,127.0.0.1," + std::to_string(fake.base) && netRadiosFromString(netRadiosToString({nr})).size() == 1);
    const auto devs = netRadioDevices({nr});
    CHECK(devs.size() == 1 && devs[0].board == "hpsdr2" && devs[0].maxRateHz == 1536000);
    if (devs.empty()) { fake.end(); return; }
    auto src = makeSource(devs[0]);
    CHECK(src != nullptr);
    if (!src) { fake.end(); return; }
    IqRing ring(1u << 20);
    TuneSettings ts;
    ts.centerHz = 7.1e6;
    ts.sampleRate = 192000;
    ts.gainDb = -12;
    CHECK(src->start(ts, ring, err));
    std::vector<cf32> got;
    // the stream is paced by the fake radio's clock, so 20000 samples come in well under a second on an idle machine; 15 s allows a loaded one
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    while (std::chrono::steady_clock::now() < end && got.size() < 20000) {
        cf32 buf[4096];
        const size_t n = ring.read(buf, 4096);
        got.insert(got.end(), buf, buf + n);
        if (!n) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    src->stop();
    CHECK(fake.rateKhz == 192);
    CHECK(fake.phase == (uint32_t)std::llround(7.1e6 * 4294967296.0 / 122.88e6) && fake.att == 12 && fake.highPackets > 0);
    CHECK(got.size() >= 20000);
    // the tone: the phase advance per sample, over the first packets before the gap (4 packets of 238)
    if (got.size() >= 952) {
        double adv = 0;
        for (size_t i = 1; i < 952; i++) adv += std::arg(got[i] * std::conj(got[i - 1]));
        const double hz = adv / 951 * 192000 / (2 * M_PI);
        CHECK(std::fabs(hz - 10e3) < 20);
        CHECK(std::fabs(std::abs(got[10]) - 4000000.0 / 8388608.0) < 1e-3);
    }
    // the gap: packet 5 never came, so one packet of 238 samples is counted lost
    CHECK(ring.dropped() >= 238);
    fake.end();
}

int main() {
    // an overall deadline: a hang must fail the test with a message, never run into the ctest timeout
    std::thread([] {
        std::this_thread::sleep_for(std::chrono::seconds(40));
        printf("hpsdr2: FAILED, no result after 40 s (hung)\n");
        fflush(stdout);
        std::_Exit(2);
    }).detach();
    testPackets();
    testStream();
    printf(fails ? "hpsdr2: FAILED\n" : "hpsdr2: all passed\n");
    return fails != 0;
}
