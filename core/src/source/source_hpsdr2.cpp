// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// OpenHPSDR Protocol 2 client ("Ethernet Protocol V2" of the openHPSDR project): the ANAN-7000DLE, 8000DLE, G2 / Saturn and the ANAN-100/200
// families with Protocol 2 firmware. Written from the public specification; Thetis and piHPSDR were read for the facts only. Receive only:
// the transmit side (DUC packets) is never sent and PTT is only read. Untested on real hardware (see docs/OPENHPSDR-P2.md).
//
// All packets are UDP and start with a 32-bit big endian sequence number. The radio listens on its base port (1024: discovery and the General
// packet) and base+1 (DDC specific), base+3 (high priority from the PC); this client tells it in the General packet which ports on this computer
// it sends to (they are ephemeral, so a second program or a test radio on the same computer does not clash):
//   discovery  PC->radio, 60 bytes, byte 4 = 2.  Reply: byte 4 = 2 idle / 3 busy, MAC at 5..10, board at 11, protocol version 12, firmware 13, ADCs 20.
//   general    PC->radio, 60 bytes: the ports to use, byte 37 = 8 (frequencies are phase words).
//   DDC spec.  PC->radio, 1444 bytes: ADC count, DDC enable bits (byte 7), per DDC (6 bytes from 17): ADC, rate in kHz (16 bit), 0, bits per sample (24).
//   high prio. PC->radio, 1444 bytes: byte 4 bit 0 = run; the DDC phase words from byte 9 (4 bytes each, f * 2^32 / 122.88 MHz); ADC0 step attenuator byte 1443.
//              Sent every 100 ms: the radio stops its stream when they stop.
//   DDC IQ     radio->PC, 1444 bytes: sequence 0..3, timestamp 4..11, bits per sample 12..13, samples 14..15, then I and Q as 24 bit big endian.
//   status     radio->PC, 60 bytes: byte 4 bit 0 = PTT, byte 5 = ADC overload bits.
#include "native_common.h"
#include "dect2/common/diag.h"
#include "../net/netcompat.h"
#include "dect2/net/netradio.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <memory>
#ifdef _WIN32
#include <iphlpapi.h>
#include <mswsock.h>
#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif
#else
#include <ifaddrs.h>
#include <net/if.h>
#include <netdb.h>
#include <sys/select.h>
#include <sys/time.h>
#endif

namespace dect2 {
namespace native {

static const double kRates2[6] = {48e3, 96e3, 192e3, 384e3, 768e3, 1536e3};

// ---------- the packets (pure functions, tested without a radio) ----------
static void put32(unsigned char* p, uint32_t v) { p[0] = (unsigned char)(v >> 24); p[1] = (unsigned char)(v >> 16); p[2] = (unsigned char)(v >> 8); p[3] = (unsigned char)v; }
static void put16(unsigned char* p, unsigned v) { p[0] = (unsigned char)(v >> 8); p[1] = (unsigned char)v; }

std::vector<unsigned char> hpsdr2DiscoveryPacket() {
    std::vector<unsigned char> b(60, 0);
    b[4] = 0x02;
    return b;
}

const char* hpsdr2BoardName(int board) {
    switch (board) {
    case 0: return "Atlas / Metis";
    case 1: return "Hermes";
    case 2: return "Hermes 2 (ANAN-10E/100B)";
    case 3: return "Angelia (ANAN-100D/200D)";
    case 4: return "Orion (ANAN-100D/200D)";
    case 5: return "Orion MkII (ANAN-7000DLE/8000DLE)";
    case 6: return "Hermes Lite";
    case 10: return "Saturn (ANAN G2)";
    default: return "OpenHPSDR radio";
    }
}

bool hpsdr2ParseDiscovery(const unsigned char* b, size_t n, Hpsdr2Info& out) {
    if (n < 14) return false;
    if (b[0] == 0xEF && b[1] == 0xFE) return false;   // a Protocol 1 radio's reply
    if (b[4] != 0x02 && b[4] != 0x03) return false;
    out = Hpsdr2Info{};
    out.busy = b[4] == 0x03;
    memcpy(out.mac, b + 5, 6);
    out.board = b[11];
    out.protocolVersion = b[12];
    out.firmware = b[13];
    out.adcs = (out.board == 0 || out.board == 1 || out.board == 2 || out.board == 6) ? 1 : 2;   // piHPSDR: Angelia and later have two ADCs (byte 20 is the DDC count)
    return true;
}

std::string hpsdr2Detail(const Hpsdr2Info& i) {
    char d[160];
    snprintf(d, sizeof d, "%s, MAC %02X:%02X:%02X:%02X:%02X:%02X, firmware %d (protocol %d.%d)", hpsdr2BoardName(i.board), i.mac[0], i.mac[1], i.mac[2], i.mac[3], i.mac[4], i.mac[5],
             i.firmware, i.protocolVersion / 10, i.protocolVersion % 10);
    return d;
}

std::vector<unsigned char> hpsdr2GeneralPacket(uint32_t seq, int basePort, int statusPort, int ddcPort) {
    std::vector<unsigned char> b(60, 0);
    put32(b.data(), seq);
    b[4] = 0;
    put16(&b[5], (unsigned)(basePort + 1));   // DDC specific
    put16(&b[7], (unsigned)(basePort + 2));   // DUC specific
    put16(&b[9], (unsigned)(basePort + 3));   // high priority from the PC
    put16(&b[11], (unsigned)statusPort);      // high priority status to the PC
    put16(&b[13], (unsigned)(basePort + 4));  // DDC audio
    put16(&b[15], (unsigned)(basePort + 5));  // DUC I/Q
    put16(&b[17], (unsigned)ddcPort);         // DDC0 I/Q to the PC
    b[37] = 0x08;                             // frequencies are phase words
    return b;
}

std::vector<unsigned char> hpsdr2DdcSpecificPacket(uint32_t seq, int adcs, unsigned ddcMask, int rateKhz) {
    std::vector<unsigned char> b(1444, 0);
    put32(b.data(), seq);
    b[4] = (unsigned char)adcs;
    b[7] = (unsigned char)(ddcMask & 0xFF);
    b[8] = (unsigned char)((ddcMask >> 8) & 0xFF);
    for (int n = 0; n < 8; n++) {
        if (!(ddcMask & (1u << n))) continue;
        unsigned char* d = &b[17 + 6 * n];
        d[0] = 0;   // ADC0
        put16(d + 1, (unsigned)rateKhz);
        d[5] = 24;  // bits per sample, at byte 22 + 6n (bytes 20 and 21 are reserved)
    }
    return b;
}

uint32_t hpsdr2PhaseWord(double hz) { return (uint32_t)std::llround(std::min(std::max(hz, 0.0), 61.44e6) * 4294967296.0 / 122.88e6); }

std::vector<unsigned char> hpsdr2HighPriorityPacket(uint32_t seq, bool run, double ddc0Hz, int attenuationDb) {
    std::vector<unsigned char> b(1444, 0);
    put32(b.data(), seq);
    b[4] = run ? 1 : 0;
    put32(&b[9], hpsdr2PhaseWord(ddc0Hz));
    b[1443] = (unsigned char)std::min(std::max(attenuationDb, 0), 31);
    return b;
}

bool hpsdr2ParseIq(const unsigned char* b, size_t n, uint32_t& seq, std::vector<cf32>& out) {
    out.clear();
    if (n < 16) return false;
    seq = (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3];
    const unsigned bits = (unsigned)b[12] << 8 | b[13];
    const size_t count = (size_t)b[14] << 8 | b[15];
    if (bits != 24 || count == 0 || 16 + count * 6 > n) return false;
    out.reserve(count);
    const unsigned char* p = b + 16;
    auto s24 = [](const unsigned char* q) { int32_t v = (int32_t)((uint32_t)q[0] << 24 | (uint32_t)q[1] << 16 | (uint32_t)q[2] << 8) >> 8; return (float)v * (1.0f / 8388608.0f); };
    for (size_t k = 0; k < count; k++, p += 6) out.emplace_back(s24(p), s24(p + 3));
    return true;
}

bool hpsdr2ParseStatus(const unsigned char* b, size_t n, bool& ptt, int& adcOverload) {
    if (n < 6) return false;
    ptt = (b[4] & 1) != 0;
    adcOverload = b[5] & 0x0F;
    return true;
}

// ---------- sockets ----------
namespace {
sock_t openUdp(int& port, bool bindEphemeral) {
    netInit();
    const sock_t s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == kBadSock) return s;
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(s, (const sockaddr*)&a, sizeof a) != 0) { sockClose(s); return kBadSock; }
    sockaddr_in got{};
    socklen_t gl = sizeof got;
    if (getsockname(s, (sockaddr*)&got, &gl) == 0) port = ntohs(got.sin_port);
    (void)bindEphemeral;
#ifdef _WIN32
    BOOL off = FALSE;
    DWORD ret = 0;
    WSAIoctl(s, SIO_UDP_CONNRESET, &off, sizeof off, nullptr, 0, &ret, nullptr, nullptr);
#endif
    int rb = 1 << 22;
    setsockopt(s, SOL_SOCKET, SO_RCVBUF, (const char*)&rb, sizeof rb);
    return s;
}

// waits up to ms for data on a or b; returns a bit mask (1 = a, 2 = b)
int waitReadable(sock_t a, sock_t b, int ms) {
    fd_set fs;
    FD_ZERO(&fs);
    FD_SET(a, &fs);
    FD_SET(b, &fs);
    timeval tv{ms / 1000, (ms % 1000) * 1000};
    const sock_t mx = a > b ? a : b;
    if (select((int)mx + 1, &fs, nullptr, nullptr, &tv) <= 0) return 0;
    return (FD_ISSET(a, &fs) ? 1 : 0) | (FD_ISSET(b, &fs) ? 2 : 0);
}

bool resolveHost(const std::string& host, int port, sockaddr_in& out) {
    netInit();
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    addrinfo* res = nullptr;
    if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &res) != 0 || !res) return false;
    memcpy(&out, res->ai_addr, sizeof out);
    freeaddrinfo(res);
    return true;
}

std::string ipText(const sockaddr_in& a) {
    char b[INET_ADDRSTRLEN] = "";
    inet_ntop(AF_INET, &a.sin_addr, b, sizeof b);
    return b;
}

std::vector<uint32_t> broadcastList() {
    std::vector<uint32_t> r{0xffffffffu};
#ifdef _WIN32
    ULONG len = 16384;
    std::vector<unsigned char> buf(len);
    auto* ad = (IP_ADAPTER_ADDRESSES*)buf.data();
    const ULONG fl = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    if (GetAdaptersAddresses(AF_INET, fl, nullptr, ad, &len) == ERROR_BUFFER_OVERFLOW) { buf.resize(len); ad = (IP_ADAPTER_ADDRESSES*)buf.data(); }
    if (GetAdaptersAddresses(AF_INET, fl, nullptr, ad, &len) == NO_ERROR) {
        for (auto* a = ad; a; a = a->Next) {   // the directed broadcast of every interface that is up
            if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
            for (auto* u = a->FirstUnicastAddress; u; u = u->Next) {
                if (!u->Address.lpSockaddr || u->Address.lpSockaddr->sa_family != AF_INET) continue;
                const unsigned bits = u->OnLinkPrefixLength;
                if (bits == 0 || bits >= 32) continue;
                r.push_back(ntohl(((const sockaddr_in*)u->Address.lpSockaddr)->sin_addr.s_addr) | (0xffffffffu >> bits));
            }
        }
    }
#else
    ifaddrs* ifa = nullptr;
    if (getifaddrs(&ifa) == 0) {
        for (auto* i = ifa; i; i = i->ifa_next) {
            if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET || !(i->ifa_flags & IFF_UP) || (i->ifa_flags & IFF_LOOPBACK)) continue;
            if (!(i->ifa_flags & IFF_BROADCAST) || !i->ifa_broadaddr) continue;
            r.push_back(ntohl(((const sockaddr_in*)i->ifa_broadaddr)->sin_addr.s_addr));
        }
        freeifaddrs(ifa);
    }
#endif
    std::sort(r.begin(), r.end());
    r.erase(std::unique(r.begin(), r.end()), r.end());
    return r;
}

// the radios that answer a discovery packet sent to each of `to` within timeoutMs
std::vector<std::pair<sockaddr_in, Hpsdr2Info>> discover2(const std::vector<sockaddr_in>& to, int timeoutMs, bool broadcast) {
    std::vector<std::pair<sockaddr_in, Hpsdr2Info>> found;
    int p = 0;
    const sock_t s = openUdp(p, true);
    if (s == kBadSock) return found;
    if (broadcast) {
        int one = 1;
        setsockopt(s, SOL_SOCKET, SO_BROADCAST, (const char*)&one, sizeof one);
    }
    const auto q = hpsdr2DiscoveryPacket();
    for (const auto& a : to) sockSendTo(s, q.data(), q.size(), a);
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    unsigned char b[512];
    while (std::chrono::steady_clock::now() < end) {
        if (!waitReadable(s, s, 50)) continue;
        sockaddr_in from{};
        socklen_t fl = sizeof from;
        const long long n = recvfrom(s, (char*)b, sizeof b, 0, (sockaddr*)&from, &fl);
        Hpsdr2Info info;
        if (n < 14 || !hpsdr2ParseDiscovery(b, (size_t)n, info)) continue;
        bool dup = false;
        for (const auto& f : found) dup = dup || f.first.sin_addr.s_addr == from.sin_addr.s_addr;
        if (!dup) found.emplace_back(from, info);
    }
    sockClose(s);
    return found;
}

class Hpsdr2Source : public NativeSource {
public:
    Hpsdr2Source(std::string host, int port) : host_(std::move(host)), port_(port) {}
    ~Hpsdr2Source() override { stop(); }

protected:
    bool openDevice(const TuneSettings& s, std::string& err) override {
        if (!resolveHost(host_, port_, radio_)) {
            DIAG_ERROR(481917, "The address %s could not be resolved to an IPv4 address, so the OpenHPSDR radio is not opened.", host_.c_str());
            err = "cannot find the address " + host_;
            openFailure_ = OpenFailure::Final;
            return false;
        }
        const auto f = discover2({radio_}, 1500, false);
        if (f.empty()) {
            DIAG_ERROR(481924, "No OpenHPSDR Protocol 2 radio answered at %s:%d, so it is not opened (wrong address, radio off, or it runs Protocol 1 firmware).", host_.c_str(), port_);
            err = "no OpenHPSDR Protocol 2 radio answered at " + host_ + ":" + std::to_string(port_) + " (wrong address, the radio is off, or it runs the old Protocol 1 firmware)";
            openFailure_ = OpenFailure::Retry;
            return false;
        }
        info_ = f[0].second;
        if (info_.busy) {
            DIAG_ERROR(481931, "The OpenHPSDR radio at %s:%d is streaming to another program, so it is not opened.", host_.c_str(), port_);
            err = "the radio is streaming to another program: stop it there first";
            openFailure_ = OpenFailure::Retry;
            return false;
        }
        int sp = 0, dp = 0;
        stSock_ = openUdp(sp, true);
        ddcSock_ = openUdp(dp, true);
        if (stSock_ == kBadSock || ddcSock_ == kBadSock) {
            DIAG_ERROR(481938, "OnAir SDR could not open the UDP ports it needs to receive from the OpenHPSDR radio, so it is not opened.");
            err = "cannot open a UDP port to receive from the radio";
            closeSockets();
            openFailure_ = OpenFailure::Final;
            return false;
        }
        statusPort_ = sp;
        ddcPort_ = dp;
        configure(s, err, false);
        std::string warn;
        err = rate_ < s.sampleRate * 0.97 ? "this radio streams up to 1.536 Msps, less than the channel asks for" : "";
        fprintf(stderr, "OpenHPSDR P2: %s at %s:%d, receiving at %.0f ksps\n", hpsdr2BoardName(info_.board), host_.c_str(), port_, rate_ / 1e3);
        fflush(stderr);
        return true;
    }
    bool configure(const TuneSettings& s, std::string& err, bool live) override {
        (void)live; (void)err;
        int k = 5;
        for (int i = 5; i >= 0; i--) if (kRates2[i] >= (s.sampleRate > 0 ? s.sampleRate : kRates2[1]) * 0.9999) k = i;
        rate_ = kRates2[k];
        requested_ = s.sampleRate;
        hz_.store(ppmCorrectedHz(s.centerHz, radioPpm(s)));
        att_.store((int)std::lround(std::min(std::max(-s.gainDb, 0.0), 31.0)));
        return true;
    }
    void closeDevice() override { closeSockets(); }
    bool restartForRate() const override { return true; }
    void interrupt() override {}
    void streamLoop() override {
        sockaddr_in gen = radio_, dd = radio_, hp = radio_;
        gen.sin_port = htons((uint16_t)port_);
        dd.sin_port = htons((uint16_t)(port_ + 1));
        hp.sin_port = htons((uint16_t)(port_ + 3));
        int unused = 0;
        const sock_t tx = openUdp(unused, true);
        if (tx == kBadSock) return;
        uint32_t gseq = 0, dseq = 0, hseq = 0;
        auto sendAll = [&](bool run) {
            const auto g = hpsdr2GeneralPacket(gseq++, port_, statusPort_, ddcPort_);
            sockSendTo(tx, g.data(), g.size(), gen);
            const auto d = hpsdr2DdcSpecificPacket(dseq++, info_.adcs, 1u, (int)std::lround(rate_ / 1000.0));
            sockSendTo(tx, d.data(), d.size(), dd);
            const auto h = hpsdr2HighPriorityPacket(hseq++, run, hz_.load(), att_.load());
            sockSendTo(tx, h.data(), h.size(), hp);
        };
        sendAll(true);
        auto lastCtl = std::chrono::steady_clock::now(), lastData = lastCtl;
        bool haveSeq = false;
        uint32_t expect = 0;
        std::vector<cf32> iq;
        unsigned char b[2048];
        while (run_) {
            const auto now = std::chrono::steady_clock::now();
            if (now - lastCtl > std::chrono::milliseconds(100)) {
                const auto h = hpsdr2HighPriorityPacket(hseq++, true, hz_.load(), att_.load());
                sockSendTo(tx, h.data(), h.size(), hp);
                lastCtl = now;
            }
            if (now - lastData > std::chrono::seconds(3)) {
                DIAG_ERROR(481945, "The OpenHPSDR radio at %s:%d sent no samples for 3 seconds (network cable, firewall blocking UDP, or another program took the radio), so the receiver is opened again.", host_.c_str(), port_);
                break;
            }
            const int r = waitReadable(ddcSock_, stSock_, 50);
            if (r & 1) {
                const long long n = recv(ddcSock_, (char*)b, sizeof b, 0);
                uint32_t seq = 0;
                if (n > 0 && hpsdr2ParseIq(b, (size_t)n, seq, iq)) {
                    lastData = std::chrono::steady_clock::now();
                    if (haveSeq && seq != expect) {
                        const uint32_t gap = seq - expect;
                        if (gap < 0x80000000u) {
                            const uint64_t lost = (uint64_t)gap * iq.size();
                            dropped_ += gap;
                            if (ring_) ring_->noteLost(lost);
                            DIAG_EVERY(481952, 5, "The OpenHPSDR radio lost %u packets of samples on the network (%llu packets so far), so there is a gap in the signal.", gap, (unsigned long long)dropped_.load());
                        }
                    }
                    haveSeq = true;
                    expect = seq + 1;
                    push(iq.data(), iq.size());
                }
            }
            if (r & 2) {
                const long long n = recv(stSock_, (char*)b, sizeof b, 0);
                bool ptt = false;
                int ov = 0;
                if (n > 0 && hpsdr2ParseStatus(b, (size_t)n, ptt, ov)) {
                    overload_ = ov;
                    if (ov) DIAG_EVERY(481959, 5, "The OpenHPSDR radio reports an ADC overload (ADC bits %d): lower the gain or add attenuation.", ov);
                }
            }
        }
        const auto h = hpsdr2HighPriorityPacket(hseq++, false, hz_.load(), att_.load());
        sockSendTo(tx, h.data(), h.size(), hp);
        sockClose(tx);
    }

public:
    uint64_t droppedPackets() const { return dropped_; }

private:
    void closeSockets() {
        if (stSock_ != kBadSock) sockClose(stSock_);
        if (ddcSock_ != kBadSock) sockClose(ddcSock_);
        stSock_ = ddcSock_ = kBadSock;
    }
    std::string host_;
    int port_;
    sockaddr_in radio_{};
    Hpsdr2Info info_;
    sock_t stSock_ = kBadSock, ddcSock_ = kBadSock;
    int statusPort_ = 0, ddcPort_ = 0;
    std::atomic<double> hz_{0};
    std::atomic<int> att_{0};
    std::atomic<int> overload_{0};
    std::atomic<uint64_t> dropped_{0};
};
} // namespace

DeviceInfo hpsdr2Device(const std::string& host, int port) {
    DeviceInfo d;
    d.kind = DeviceInfo::Native;
    d.board = "hpsdr2";
    d.nativeArgs = host + ":" + std::to_string(port);
    d.serial = d.nativeArgs;
    d.name = std::string("ANAN / OpenHPSDR P2 ") + (port == 1024 ? host : d.nativeArgs) + " (network)";
    for (double r : kRates2) d.rateRanges.push_back({r, r});
    d.minRateHz = kRates2[0];
    d.maxRateHz = kRates2[5];
    d.minFreqHz = 10e3;
    d.maxFreqHz = 61.44e6;
    d.gainMinDb = -31;
    d.gainMaxDb = 0;
    d.gainNote = "The gain control is the radio's step attenuator on ADC0: 0 dB is full sensitivity, -31 dB the most attenuation. Use it when the ADC overloads.";
    d.settings = {ppmSetting(0.1)};
    return d;
}

bool hpsdr2Probe(const std::string& host, int port, int timeoutMs, std::string& err) {
    sockaddr_in a{};
    if (!resolveHost(host, port, a)) { DIAG_ERROR(481966, "The address %s could not be resolved to an IPv4 address, so no OpenHPSDR radio is looked for there.", host.c_str()); err = "cannot find the address " + host; return false; }
    if (!discover2({a}, timeoutMs, false).empty()) return true;
    err = "no OpenHPSDR Protocol 2 radio answered at " + host + ":" + std::to_string(port) + " (wrong address, the radio is off, or it runs the old Protocol 1 firmware)";
    return false;
}

std::unique_ptr<IqSource> makeHpsdr2(const DeviceInfo& d) {
    std::string host = d.nativeArgs;
    int port = 1024;
    const size_t c = host.rfind(':');
    if (c != std::string::npos && c > 0) { port = atoi(host.c_str() + c + 1); host = host.substr(0, c); }
    return std::make_unique<Hpsdr2Source>(host, port);
}

} // namespace native

std::vector<FoundNetRadio> discoverHpsdr2(int timeoutMs) {
    std::vector<sockaddr_in> to;
    for (uint32_t b : native::broadcastList()) {
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons(1024);
        a.sin_addr.s_addr = htonl(b);
        to.push_back(a);
    }
    std::vector<FoundNetRadio> out;
    for (const auto& f : native::discover2(to, timeoutMs, true)) {
        FoundNetRadio r;
        r.host = native::ipText(f.first);
        r.busy = f.second.busy;
        r.detail = native::hpsdr2Detail(f.second);
        out.push_back(r);
    }
    return out;
}

} // namespace dect2
