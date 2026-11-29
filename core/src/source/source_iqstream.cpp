// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// IQ stream: complex samples that another program sends over the network (docs/IQ-STREAM.md). Receive only: the sender has the receiver,
// so its frequency and its sample rate are the stream's, and OnAir follows them.
//
// The stream is a TCP server OnAir connects to. Every packet is a 36-byte header and interleaved I and Q, all little endian:
//    0 uint32  size of the packet in bytes, header included
//    4 uint32  sequence number, one more per packet
//    8 uint32  sample rate, Hz
//   12 uint32  bandwidth of the signal, Hz
//   16 uint32  centre frequency, Hz, the low 32 bits
//   20 uint64  time of the first sample, ns since 1970
//   28 uint32  centre frequency, bits 32 to 47 in the upper 16 bits
//   32 uint32  sample format; the low byte is the bits per I and per Q: 32 (float), 16 (half float) or 8
//   36         8-bit only: a float32 scale; the samples are the signed bytes divided by it
// A packet holds at most 20 000 IQ pairs.
//
// Over UDP (the address starts with "udp:") OnAir listens on a port and every datagram is one such packet, whole (seen from a
// real sender: 2000 pairs of 8-bit samples in datagrams of 4040 bytes, which the network carries in pieces). A datagram that is not a packet is left out; one sender is
// listened to at a time (another is taken when the first was silent for two seconds); a packet that comes late or twice is left out.
//
// Without a header (the address is followed by '|' and an IqStreamRaw text, "cs16,rate=2000000,skip=0") the stream is nothing but
// interleaved I and Q: unsigned or signed bytes, 16-bit integers or 32-bit floats. The rate is the one typed, the frequency is the
// one OnAir is set to (nothing in the stream says it), and lost samples cannot be seen. Over TCP the bytes are one stream; over UDP
// every datagram holds whole pairs. "skip" leaves bytes out in front: of every datagram, or of the connection (another format's header).
//
// What this file does with it, and nothing more:
//  - the first packet gives the rate, the frequency and the sample type, so a start waits for it;
//  - the samples go to the receiver as they are, times the gain. A stream slower than the rate the mode asks for is interpolated to a
//    whole multiple of its own rate (a 25 kHz stream of one channel, for a receiver that wants 1 Msps);
//  - the stream's frequency, rate and type are published (iqStreamState) and the app puts its frequency box there;
//  - a missing sequence number is counted as lost samples;
//  - a sender that closes is connected to again (NativeSource), a silent one is waited for.
#include "../net/tcp_client.h"
#include "native_common.h"
#include "dect2/common/platform.h"
#include "dect2/dsp/resampler.h"
#include "dect2/net/net_proto.h"
#include "dect2/net/netradio.h"
#include <map>

namespace dect2 {

const char* iqStreamRawTypeKey(int type) {
    static const char* const k[IqStreamRaw::TypeCount] = {"cu8", "cs8", "cs16", "cs16be", "cf32", "cf32be"};
    return type >= 0 && type < IqStreamRaw::TypeCount ? k[type] : "";
}
int iqStreamRawBits(int type) { return type <= IqStreamRaw::Cs8 ? 8 : type <= IqStreamRaw::Cs16be ? 16 : 32; }

std::string iqStreamRawText(const IqStreamRaw& r) {
    char b[96];
    snprintf(b, sizeof b, "%s,rate=%.0f", iqStreamRawTypeKey(r.type), r.rateHz);
    std::string t = b;
    if (r.skip > 0) t += ",skip=" + std::to_string(r.skip);
    return t;
}

bool iqStreamRawParse(const std::string& text, IqStreamRaw& out, std::string& err) {
    IqStreamRaw r;
    bool type = false;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t e = text.find(',', pos);
        if (e == std::string::npos) e = text.size();
        const std::string kv = text.substr(pos, e - pos);
        pos = e + 1;
        if (kv.empty()) continue;
        if (kv.compare(0, 5, "rate=") == 0) r.rateHz = atof(kv.c_str() + 5);
        else if (kv.compare(0, 5, "skip=") == 0) r.skip = atoi(kv.c_str() + 5);
        else {
            int t = 0;
            while (t < IqStreamRaw::TypeCount && kv != iqStreamRawTypeKey(t)) t++;
            if (t == IqStreamRaw::TypeCount) { err = "unknown sample type \"" + kv + "\" (cu8, cs8, cs16, cs16be, cf32 or cf32be)"; return false; }
            r.type = (IqStreamRaw::Type)t;
            type = true;
        }
    }
    if (!type) { err = "no sample type (cu8, cs8, cs16, cs16be, cf32 or cf32be)"; return false; }
    if (!(r.rateHz >= 1e3 && r.rateHz <= 100e6)) { err = "a stream without a header needs its sample rate, 1 kHz to 100 MHz"; return false; }
    if (r.skip < 0 || r.skip > 65535) { err = "skip: 0 to 65535 bytes"; return false; }
    out = r;
    return true;
}

namespace native {

namespace {

constexpr int kConnectMs = 8000;
std::atomic<int> gFirstPacketMs{5000};   // a start waits this long for the first packet
constexpr int kReadMs = 200;           // the longest a read waits before it looks whether to stop
constexpr size_t kHeaderBytes = 36;
constexpr uint32_t kMaxPairs = 20000;
constexpr int kMaxFactor = 512;        // the most a narrow stream is interpolated by
constexpr double kGainMaxDb = 140;
constexpr double kSenderHoldSec = 2.0; // UDP: another sender is taken when the one listened to was silent this long

// UDP: a socket that listens on host:port of this computer (IPv4; 0.0.0.0 = every network interface; a multicast group is joined)
sock_t udpListen(const std::string& host, int port, std::string& err) {
    netInit();
    in_addr ip{};
    if (port < 1 || port > 65535 || inet_pton(AF_INET, host.c_str(), &ip) != 1) {
        err = "bad address " + host + ":" + std::to_string(port) + " (0.0.0.0 for every network interface, an address of this computer or a multicast group, and the port)";
        return kBadSock;
    }
    const bool multi = (ntohl(ip.s_addr) >> 28) == 14;
    const sock_t s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s == kBadSock) { err = "cannot open a UDP socket"; return kBadSock; }
    if (multi) { int on = 1; setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char*)&on, sizeof on); }   // a group can have several listeners
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    a.sin_addr.s_addr = multi ? htonl(INADDR_ANY) : ip.s_addr;
    if (bind(s, (const sockaddr*)&a, sizeof a) != 0) {
        err = "cannot listen on UDP port " + std::to_string(port) + " at " + host + " (another program has the port, or the address is not one of this computer)";
        sockClose(s);
        return kBadSock;
    }
    if (multi) {
        ip_mreq mr{};
        mr.imr_multiaddr = ip;
        mr.imr_interface.s_addr = htonl(INADDR_ANY);
        if (setsockopt(s, IPPROTO_IP, IP_ADD_MEMBERSHIP, (const char*)&mr, sizeof mr) != 0) { err = "cannot join the multicast group " + host; sockClose(s); return kBadSock; }
    }
    for (int rcv : {16 << 20, 8 << 20, 4 << 20}) if (setsockopt(s, SOL_SOCKET, SO_RCVBUF, (const char*)&rcv, sizeof rcv) == 0) break;   // a datagram that finds no room is lost
    return s;
}

uint32_t le32(const unsigned char* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
uint64_t le64(const unsigned char* p) { return (uint64_t)le32(p) | ((uint64_t)le32(p + 4) << 32); }

// IEEE half floats as floats, one table; infinite and not-a-number values are taken as zero
struct HalfLut {
    std::vector<float> v;
    HalfLut() : v(65536) {
        for (uint32_t h = 0; h < 65536; h++) {
            const uint32_t e = (h >> 10) & 31, m = h & 1023;
            float f;
            if (e == 31) f = 0;
            else if (e == 0) f = std::ldexp((float)m, -24);
            else f = std::ldexp((float)(m | 1024), (int)e - 25);
            v[h] = (h & 0x8000) ? -f : f;
        }
    }
};
const float* halfLut() { static const HalfLut l; return l.v.data(); }

// what each running stream says of itself (by address), for the app
std::mutex gStateMu;
std::map<std::string, IqStreamState> gState;

} // namespace

bool iqStreamDecodeHeader(const unsigned char* h, IqStreamHeader& o) {
    o.size = le32(h);
    o.seq = le32(h + 4);
    o.rateHz = le32(h + 8);
    o.bandwidthHz = le32(h + 12);
    o.centreHz = (double)(((uint64_t)(le32(h + 28) >> 16) << 32) | le32(h + 16));
    o.timeNs = le64(h + 20);
    o.bits = (int)(le32(h + 32) & 0xFF);
    if (o.bits != 8 && o.bits != 16 && o.bits != 32) return false;
    o.payloadAt = kHeaderBytes + (o.bits == 8 ? 4 : 0);
    const size_t pair = (size_t)o.bits / 4;   // bytes per IQ pair
    if (o.rateHz == 0 || o.size < o.payloadAt || (o.size - o.payloadAt) % pair) return false;
    o.samples = (uint32_t)((o.size - o.payloadAt) / pair);
    return o.samples <= kMaxPairs;
}

void iqStreamSetFirstPacketMsForTest(int ms) { gFirstPacketMs = ms; }

bool iqStreamStateOf(const std::string& addr, IqStreamState& out) {
    std::lock_guard<std::mutex> lk(gStateMu);
    const auto it = gState.find(addr);
    if (it == gState.end()) return false;
    out = it->second;
    return out.running;
}

class IqStreamSource : public NativeSource {
public:
    explicit IqStreamSource(std::string addr) : addr_(std::move(addr)), udp_(addr_.compare(0, 4, "udp:") == 0) {
        const size_t bar = addr_.find('|'), from = udp_ ? 4 : 0;
        where_ = addr_.substr(from, bar == std::string::npos ? bar : bar - from);
        if (bar != std::string::npos) { raw_ = true; rawOk_ = iqStreamRawParse(addr_.substr(bar + 1), rawFmt_, rawErr_); }
    }
    ~IqStreamSource() override { stop(); }

protected:
    bool openDevice(const TuneSettings& s, std::string& err) override {
        std::string host, e;
        int port = 0;
        if (!netp::splitHostPort(where_, host, port)) { err = "IQ stream: bad address " + where_ + " (host:port)"; openFailure_ = OpenFailure::Final; return false; }
        if (raw_ && !rawOk_) { err = "IQ stream: " + rawErr_; openFailure_ = OpenFailure::Final; return false; }
        const sock_t k = udp_ ? udpListen(host, port, e) : tcpConnect(host, port, kConnectMs, e);
        if (k == kBadSock) { err = "IQ stream: " + e; openFailure_ = OpenFailure::Final; return false; }
        {
            std::lock_guard<std::mutex> lk(sockMu_);   // against abortOpen() from stop()
            sock_ = k;
            if (openCancelled()) { err = "IQ stream: stopped"; return false; }
        }
        // the first packet says the rate, which the receiver must know before it starts
        acc_.clear(); at_ = 0;
        haveSeq_ = false;
        haveFrom_ = false;
        if (raw_) {   // nothing to wait for: what the samples are was typed
            base_ = rawFmt_.rateHz;
            bits_ = iqStreamRawBits(rawFmt_.type);
            bandwidth_ = 0;
            centre_ = s.centerHz;
            skipLeft_ = (size_t)rawFmt_.skip;
            change_++;
            fprintf(stderr, "IQ stream: %s without a header, taken as %s at %.6g Msps\n", where_.c_str(), iqStreamRawTypeKey(rawFmt_.type), base_ / 1e6);
            fflush(stderr);
            sockRecvTimeout(sock_, kReadMs);
            return configure(s, err, false);
        }
        sockRecvTimeout(sock_, udp_ ? kReadMs : gFirstPacketMs.load());
        IqStreamHeader h;
        std::string why;
        if (!(udp_ ? firstDatagram(h, why) : firstPacket(h, why))) {
            err = "IQ stream: " + addr_ + " " + why;
            openFailure_ = OpenFailure::Final;
            return false;
        }
        base_ = h.rateHz;
        setFormat(h);
        fprintf(stderr, "IQ stream: %s sends %.6f MHz, %.6g Msps (bandwidth %.6g MHz), %d-bit samples\n", addr_.c_str(), h.centreHz / 1e6, h.rateHz / 1e6,
                h.bandwidthHz / 1e6, h.bits);
        fflush(stderr);
        sockRecvTimeout(sock_, kReadMs);
        return configure(s, err, false);
    }
    // live: the gain, and a note when the frequency asked for is not the stream's. Not live (the stream thread does not run): the rate too
    bool configure(const TuneSettings& s, std::string& err, bool live) override {
        if (sock_ == kBadSock) return false;
        gain_ = (float)std::pow(10.0, std::min(std::max(s.gainDb, 0.0), kGainMaxDb) / 20.0);
        if (!live) {
            int f = 1;
            if (s.sampleRate > base_ * 1.0001) f = (int)std::ceil(s.sampleRate / base_ - 1e-6);
            if (f > kMaxFactor) {
                char b[200];
                snprintf(b, sizeof b, "IQ stream: the stream has %.6g Msps and this mode asks for %.6g Msps: too far apart, send a faster stream", base_ / 1e6, s.sampleRate / 1e6);
                err = b;
                openFailure_ = OpenFailure::Final;
                return false;
            }
            if (f > 1 && !up_.configure(base_, base_ * f)) { err = "IQ stream: no interpolation filter for this rate"; openFailure_ = OpenFailure::Final; return false; }
            up_.reset();
            factor_ = f;
            rate_ = base_ * f;
            publish();
        }
        requested_ = s.sampleRate;
        if (raw_) {   // the stream does not say where it is: it is where OnAir is set to
            if (centre_.load() != s.centerHz) { centre_ = s.centerHz; if (live) publish(); }
            return true;
        }
        const double c = centre_.load();
        if (live && s.centerHz > 0 && std::fabs(s.centerHz - c) > 1.0) {
            char b[200];
            snprintf(b, sizeof b, "the IQ stream is on %.6f MHz: its sender has the receiver, tune it there", c / 1e6);
            addNote(err, b);
        }
        return true;
    }
    void closeDevice() override {
        {
            std::lock_guard<std::mutex> lk(sockMu_);
            if (sock_ != kBadSock) { sockShutdown(sock_); sockClose(sock_); }
            sock_ = kBadSock;
        }
        std::lock_guard<std::mutex> lk(gStateMu);
        gState.erase(addr_);
    }
    void streamLoop() override {
        setThreadPriority(ThreadPriority::Realtime);
        if (!udp_) {   // a deep receive buffer: the sender leaves packets out when it finds the connection full
            const int want = 8 << 20;
            setsockopt(sock_, SOL_SOCKET, SO_RCVBUF, (const char*)&want, sizeof want);
        }
        std::vector<unsigned char> buf(1 << 20);
        statT0_ = std::chrono::steady_clock::now();
        winBytes_ = 0;
        bool ok = raw_ || drain();   // what came with the first packet
        while (run_ && ok) {
            sockaddr_in from{};
            const long long k = udp_ ? recvDatagram(buf.data(), buf.size(), from) : sockRecv(sock_, buf.data(), buf.size());
            if (k < 0 && recvTimedOut()) continue;   // a silent sender (its squelch is closed) is waited for
            if (udp_) {
                if (k < 0) break;
                if (raw_) rawDatagram(buf.data(), (size_t)k, from);
                else ok = datagram(buf.data(), (size_t)k, from);
            } else {
                if (k <= 0) break;                   // closed or failed
                acc_.insert(acc_.end(), buf.data(), buf.data() + k);
                winBytes_ += (uint64_t)k;
                if (raw_) rawBytes();
                else ok = drain();
            }
            meter();
        }
        if (run_) {
            fprintf(stderr, "IQ stream: %s %s\n", addr_.c_str(), ok ? "ended" : why_.c_str());
            fflush(stderr);
        }
    }
    // stop() while an open waits for the first packet: the wait returns at once
    void abortOpen() override {
        std::lock_guard<std::mutex> lk(sockMu_);
        if (sock_ != kBadSock) sockShutdown(sock_);
    }

private:
    static bool recvTimedOut() {
#ifdef _WIN32
        const int e = WSAGetLastError();
        return e == WSAETIMEDOUT || e == WSAEWOULDBLOCK;
#else
        return errno == EAGAIN || errno == EWOULDBLOCK;
#endif
    }
    // reads until one whole packet is in acc_ (it stays there for the stream thread)
    bool firstPacket(IqStreamHeader& h, std::string& why) {
        unsigned char buf[65536];
        for (;;) {
            if (acc_.size() >= kHeaderBytes) {
                if (!iqStreamDecodeHeader(acc_.data(), h)) { why = "connected, but what it sends is not an IQ stream with a header"; return false; }
                if (acc_.size() >= h.size) return true;
            }
            const long long k = sockRecv(sock_, buf, sizeof buf);
            if (k <= 0) {
                why = k < 0 && recvTimedOut() ? "connected, but sent no samples within " + std::to_string((gFirstPacketMs.load() + 500) / 1000) + " s (a sender held by its squelch sends nothing)"
                                              : "closed the connection";
                return false;
            }
            acc_.insert(acc_.end(), buf, buf + k);
        }
    }
    long long recvDatagram(unsigned char* b, size_t n, sockaddr_in& from) {
        socklen_t fl = sizeof from;
        return recvfrom(sock_, (char*)b, (int)n, 0, (sockaddr*)&from, &fl);
    }
    // UDP: is this datagram from the sender that is listened to? The first one is; another takes over after kSenderHoldSec of silence
    bool fromSender(const sockaddr_in& from) {
        const auto now = std::chrono::steady_clock::now();
        const bool same = haveFrom_ && from.sin_addr.s_addr == from_.sin_addr.s_addr && from.sin_port == from_.sin_port;
        if (haveFrom_ && !same) {
            if (std::chrono::duration<double>(now - fromT_).count() < kSenderHoldSec) return false;
            fprintf(stderr, "IQ stream: %s: another sender took over\n", addr_.c_str());
            fflush(stderr);
            haveSeq_ = false;
        }
        from_ = from; haveFrom_ = true; fromT_ = now;
        return true;
    }
    // UDP: waits for the first datagram that is a packet (it stays in acc_ for the stream thread)
    bool firstDatagram(IqStreamHeader& h, std::string& why) {
        std::vector<unsigned char> buf(65536);
        const auto t0 = std::chrono::steady_clock::now();
        bool other = false;
        while (std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() < gFirstPacketMs.load()) {
            if (openCancelled()) { why = "stopped"; return false; }
            sockaddr_in from{};
            const long long k = recvDatagram(buf.data(), buf.size(), from);
            if (k < 0 && recvTimedOut()) continue;
            if (k < 0) { why = "cannot be read"; return false; }
            if ((size_t)k < kHeaderBytes || !iqStreamDecodeHeader(buf.data(), h) || h.size > (size_t)k) { other = true; continue; }
            fromSender(from);
            acc_.assign(buf.data(), buf.data() + h.size);
            return true;
        }
        const std::string sec = std::to_string((gFirstPacketMs.load() + 500) / 1000) + " s";
        why = other ? "got datagrams within " + sec + ", but none is a packet of an IQ stream with a header"
                    : "got nothing within " + sec + " (does the sender send to this computer and this port? A sender held by its squelch sends nothing)";
        return false;
    }
    // UDP: one datagram of the running stream. false: the stream cannot go on as it is (why_)
    bool datagram(const unsigned char* p, size_t n, const sockaddr_in& from) {
        IqStreamHeader h;
        if (n < kHeaderBytes || !iqStreamDecodeHeader(p, h) || h.size > n) return true;   // something else on the port
        if (!fromSender(from)) return true;
        winBytes_ += n;
        if (h.rateHz != base_) { why_ = "changed its sample rate: the stream is opened again"; return false; }
        if (haveSeq_) {
            const int32_t step = (int32_t)(h.seq - seq_);
            if (step <= 0 && step > -1000 && ++late_ <= 16) return true;   // late or twice (more in a row: the sender started to count again)
        }
        late_ = 0;
        packet(h, p);
        return true;
    }
    void setFormat(const IqStreamHeader& h) {
        centre_ = h.centreHz;
        bandwidth_ = h.bandwidthHz;
        bits_ = h.bits;
        change_++;
        publish();
    }
    // every whole packet in acc_. false: the stream cannot go on as it is (why_)
    bool drain() {
        for (;;) {
            if (acc_.size() - at_ < kHeaderBytes) break;
            IqStreamHeader h;
            if (!iqStreamDecodeHeader(acc_.data() + at_, h)) { why_ = "sent something that is not a packet of the stream: connecting again"; return false; }
            if (acc_.size() - at_ < h.size) break;
            if (h.rateHz != base_) { why_ = "changed its sample rate: the stream is opened again"; return false; }
            packet(h, acc_.data() + at_);
            at_ += h.size;
        }
        if (at_ == acc_.size()) { acc_.clear(); at_ = 0; }
        else if (at_ > (1u << 20)) { acc_.erase(acc_.begin(), acc_.begin() + (std::ptrdiff_t)at_); at_ = 0; }
        return true;
    }
    void packet(const IqStreamHeader& h, const unsigned char* p) {
        if (haveSeq_ && h.seq != seq_ + 1) {
            const uint32_t gap = h.seq - seq_ - 1;
            if (gap < 1000000) {   // (more: the sender started to count again)
                const uint64_t lost = (uint64_t)gap * h.samples;
                lost_ += lost;
                if (ring_) ring_->noteLost(lost * (uint64_t)factor_);
            }
        }
        seq_ = h.seq; haveSeq_ = true;
        if (h.centreHz != centre_.load() || h.bits != bits_ || h.bandwidthHz != bandwidth_) {
            if (h.centreHz != centre_.load()) { fprintf(stderr, "IQ stream: %s is now on %.6f MHz\n", addr_.c_str(), h.centreHz / 1e6); fflush(stderr); }
            setFormat(h);
        }
        const unsigned char* d = p + h.payloadAt;
        if (h.bits == 32) emit(d, h.samples, Fmt::F32, 1);
        else if (h.bits == 16) emit(d, h.samples, Fmt::Half, 1);
        else {
            float scale;
            std::memcpy(&scale, p + kHeaderBytes, 4);
            emit(d, h.samples, Fmt::S8, std::isfinite(scale) && scale > 0 ? 1 / scale : 1 / 128.f);
        }
    }
    // without a header, TCP: the whole pairs in acc_; what is left of a pair waits for the rest
    void rawBytes() {
        const size_t at = std::min(skipLeft_, acc_.size());
        skipLeft_ -= at;
        const size_t pair = (size_t)bits_ / 4, n = (acc_.size() - at) / pair;
        rawEmit(acc_.data() + at, n);
        acc_.erase(acc_.begin(), acc_.begin() + (std::ptrdiff_t)(at + n * pair));
    }
    // without a header, UDP: the whole pairs of one datagram
    void rawDatagram(const unsigned char* p, size_t n, const sockaddr_in& from) {
        if (!fromSender(from)) return;
        winBytes_ += n;
        const size_t skip = (size_t)rawFmt_.skip;
        if (n > skip) rawEmit(p + skip, (n - skip) / ((size_t)bits_ / 4));
    }
    void rawEmit(const unsigned char* d, size_t n) {
        switch (rawFmt_.type) {
        case IqStreamRaw::Cu8: emit(d, n, Fmt::U8, 1 / 127.5f); break;
        case IqStreamRaw::Cs8: emit(d, n, Fmt::S8, 1 / 128.f); break;
        case IqStreamRaw::Cs16: emit(d, n, Fmt::S16, 1 / 32768.f); break;
        case IqStreamRaw::Cs16be: emit(d, n, Fmt::S16be, 1 / 32768.f); break;
        case IqStreamRaw::Cf32: emit(d, n, Fmt::F32, 1); break;
        default: emit(d, n, Fmt::F32be, 1); break;
        }
    }
    enum class Fmt { F32, F32be, Half, S16, S16be, S8, U8 };
    // n IQ pairs at d to the receiver: each value times k (what makes full scale 1) times the gain
    void emit(const unsigned char* d, size_t n, Fmt f, float k) {
        if (!n) return;
        conv_.resize(n);
        const float g = gain_.load() * k;
        switch (f) {
        case Fmt::F32:
            for (size_t i = 0; i < n; i++) {
                float re, im;
                std::memcpy(&re, d + 8 * i, 4); std::memcpy(&im, d + 8 * i + 4, 4);
                conv_[i] = cf32(re * g, im * g);
            }
            break;
        case Fmt::F32be:
            for (size_t i = 0; i < n; i++) {
                const unsigned char* q = d + 8 * i;
                const uint32_t a = ((uint32_t)q[0] << 24) | ((uint32_t)q[1] << 16) | ((uint32_t)q[2] << 8) | q[3];
                const uint32_t b = ((uint32_t)q[4] << 24) | ((uint32_t)q[5] << 16) | ((uint32_t)q[6] << 8) | q[7];
                float re, im;
                std::memcpy(&re, &a, 4); std::memcpy(&im, &b, 4);
                conv_[i] = cf32(re * g, im * g);
            }
            break;
        case Fmt::Half: {
            const float* lut = halfLut();
            for (size_t i = 0; i < n; i++)
                conv_[i] = cf32(lut[d[4 * i] | (d[4 * i + 1] << 8)] * g, lut[d[4 * i + 2] | (d[4 * i + 3] << 8)] * g);
            break;
        }
        case Fmt::S16:
            for (size_t i = 0; i < n; i++)
                conv_[i] = cf32((float)(int16_t)(d[4 * i] | (d[4 * i + 1] << 8)) * g, (float)(int16_t)(d[4 * i + 2] | (d[4 * i + 3] << 8)) * g);
            break;
        case Fmt::S16be:
            for (size_t i = 0; i < n; i++)
                conv_[i] = cf32((float)(int16_t)((d[4 * i] << 8) | d[4 * i + 1]) * g, (float)(int16_t)((d[4 * i + 2] << 8) | d[4 * i + 3]) * g);
            break;
        case Fmt::S8:
            for (size_t i = 0; i < n; i++) conv_[i] = cf32((float)(int8_t)d[2 * i] * g, (float)(int8_t)d[2 * i + 1] * g);
            break;
        case Fmt::U8:
            for (size_t i = 0; i < n; i++) conv_[i] = cf32(((float)d[2 * i] - 127.5f) * g, ((float)d[2 * i + 1] - 127.5f) * g);
            break;
        }
        scrubNonFinite(conv_.data(), n);
        if (factor_ > 1) {
            upOut_.clear();
            up_.process(conv_.data(), n, upOut_);
            push(upOut_.data(), upOut_.size());
        } else push(conv_.data(), n);
    }
    // once a second: the speed of the stream, for the status line
    void meter() {
        const auto now = std::chrono::steady_clock::now();
        const double sec = std::chrono::duration<double>(now - statT0_).count();
        if (sec < 1.0) return;
        mbit_ = winBytes_ * 8.0 / sec / 1e6;
        statT0_ = now; winBytes_ = 0;
        publish();
    }
    void publish() {
        IqStreamState st;
        st.running = true;
        st.change = change_;
        st.centreHz = centre_.load();
        st.rateHz = base_;
        st.bandwidthHz = bandwidth_;
        st.bits = bits_;
        st.factor = factor_;
        st.mbitPerSec = mbit_;
        st.lostSamples = lost_;
        st.header = !raw_;
        std::lock_guard<std::mutex> lk(gStateMu);
        gState[addr_] = st;
    }

    std::string addr_, why_;
    std::string where_;                // host:port of addr_
    bool raw_ = false, rawOk_ = false; // a stream without a header, and whether what was typed for it can be used
    IqStreamRaw rawFmt_;
    std::string rawErr_;
    size_t skipLeft_ = 0;              // TCP without a header: bytes of the connection still to leave out
    const bool udp_;                   // datagrams to a port of this computer, not a TCP connection to the sender
    sockaddr_in from_{};               // UDP: the sender that is listened to, and when it was last heard
    bool haveFrom_ = false;
    int late_ = 0;                     // UDP: packets in a row with a number that was already there
    std::chrono::steady_clock::time_point fromT_{};
    sock_t sock_ = kBadSock;
    std::mutex sockMu_;
    std::vector<unsigned char> acc_;   // the bytes that arrived and are not yet a whole packet (from at_)
    size_t at_ = 0;
    double base_ = 0;                  // the stream's own rate
    double bandwidth_ = 0;
    int bits_ = 0;
    int factor_ = 1;                   // rate_ = base_ * factor_
    std::atomic<double> centre_{0};
    std::atomic<float> gain_{1};
    uint64_t change_ = 0;              // counts the changes of the stream's frequency and type
    uint32_t seq_ = 0;
    bool haveSeq_ = false;
    uint64_t lost_ = 0;
    RationalResampler up_;
    std::vector<cf32> upOut_;
    std::chrono::steady_clock::time_point statT0_{};
    uint64_t winBytes_ = 0;
    double mbit_ = 0;
};

// The entry of the stream a sender serves at host:port
DeviceInfo iqStreamDevice(const std::string& host, int port, bool udp, const std::string& raw) {
    DeviceInfo d;
    d.kind = DeviceInfo::Native;
    d.board = "iqstream";
    const bool v6 = host.find(':') != std::string::npos;
    const std::string hp = (v6 ? "[" + host + "]" : host) + ":" + std::to_string(port);
    d.nativeArgs = (udp ? "udp:" : "") + hp + (raw.empty() ? "" : "|" + raw);
    d.serial = d.nativeArgs;
    IqStreamRaw r;
    std::string e;
    const bool known = !raw.empty() && iqStreamRawParse(raw, r, e);
    d.name = (udp ? "IQ stream UDP " : "IQ stream ") + hp + (known ? std::string(" ") + iqStreamRawTypeKey(r.type) : "") + " (network)";
    // the stream has the rate and the frequency: these only say that OnAir takes what comes
    d.minRateHz = 1e3; d.maxRateHz = 100e6;
    d.minFreqHz = 0; d.maxFreqHz = 281e12;
    d.gainMinDb = 0; d.gainMaxDb = kGainMaxDb;
    d.gainNote = "IQ stream: a digital gain, the samples times a factor (0 dB = as they arrive). The receiver's own gain is set in the program that sends the stream";
    return d;
}

std::unique_ptr<IqSource> makeIqStream(const DeviceInfo& d) { return std::make_unique<IqStreamSource>(d.nativeArgs); }

bool iqStreamProbe(const std::string& host, int port, int timeoutMs, std::string& err, bool udp, const std::string& raw) {
    std::string e;
    IqStreamRaw r;
    if (!raw.empty() && !iqStreamRawParse(raw, r, err)) return false;
    const sock_t k = udp ? udpListen(host, port, e) : tcpConnect(host, port, timeoutMs, e);
    if (k == kBadSock) { err = e; return false; }
    sockShutdown(k);
    sockClose(k);
    return true;
}

} // namespace native

bool iqStreamState(const std::string& addr, IqStreamState& out) { return native::iqStreamStateOf(addr, out); }   // declared in dect2/net/netradio.h

} // namespace dect2
