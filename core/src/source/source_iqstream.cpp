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
namespace native {

namespace {

constexpr int kConnectMs = 8000;
std::atomic<int> gFirstPacketMs{5000};   // a start waits this long for the first packet
constexpr int kReadMs = 200;           // the longest a read waits before it looks whether to stop
constexpr size_t kHeaderBytes = 36;
constexpr uint32_t kMaxPairs = 20000;
constexpr int kMaxFactor = 512;        // the most a narrow stream is interpolated by
constexpr double kGainMaxDb = 140;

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
    explicit IqStreamSource(std::string addr) : addr_(std::move(addr)) {}
    ~IqStreamSource() override { stop(); }

protected:
    bool openDevice(const TuneSettings& s, std::string& err) override {
        std::string host, e;
        int port = 0;
        if (!netp::splitHostPort(addr_, host, port)) { err = "IQ stream: bad address " + addr_ + " (host:port)"; openFailure_ = OpenFailure::Final; return false; }
        const sock_t k = tcpConnect(host, port, kConnectMs, e);
        if (k == kBadSock) { err = "IQ stream: " + e; openFailure_ = OpenFailure::Final; return false; }
        {
            std::lock_guard<std::mutex> lk(sockMu_);   // against abortOpen() from stop()
            sock_ = k;
            if (openCancelled()) { err = "IQ stream: stopped"; return false; }
        }
        // the first packet says the rate, which the receiver must know before it starts
        acc_.clear(); at_ = 0;
        haveSeq_ = false;
        sockRecvTimeout(sock_, gFirstPacketMs.load());
        IqStreamHeader h;
        std::string why;
        if (!firstPacket(h, why)) {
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
        {   // a deep receive buffer: the sender leaves packets out when it finds the connection full
            const int want = 8 << 20;
            setsockopt(sock_, SOL_SOCKET, SO_RCVBUF, (const char*)&want, sizeof want);
        }
        std::vector<unsigned char> buf(1 << 20);
        statT0_ = std::chrono::steady_clock::now();
        winBytes_ = 0;
        bool ok = drain();   // what came with the first packet
        while (run_ && ok) {
            const long long k = sockRecv(sock_, buf.data(), buf.size());
            if (k < 0 && recvTimedOut()) continue;   // a silent sender (its squelch is closed) is waited for
            if (k <= 0) break;                       // closed or failed
            acc_.insert(acc_.end(), buf.data(), buf.data() + k);
            winBytes_ += (uint64_t)k;
            ok = drain();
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
        const size_t n = h.samples;
        if (!n) return;
        conv_.resize(n);
        const unsigned char* d = p + h.payloadAt;
        const float g = gain_.load();
        if (h.bits == 32) {
            for (size_t i = 0; i < n; i++) {
                float re, im;
                std::memcpy(&re, d + 8 * i, 4); std::memcpy(&im, d + 8 * i + 4, 4);
                conv_[i] = cf32(re * g, im * g);
            }
        } else if (h.bits == 16) {
            const float* lut = halfLut();
            for (size_t i = 0; i < n; i++)
                conv_[i] = cf32(lut[d[4 * i] | (d[4 * i + 1] << 8)] * g, lut[d[4 * i + 2] | (d[4 * i + 3] << 8)] * g);
        } else {
            float scale;
            std::memcpy(&scale, p + kHeaderBytes, 4);
            const float k = std::isfinite(scale) && scale > 0 ? g / scale : g / 128.f;
            for (size_t i = 0; i < n; i++) conv_[i] = cf32((float)(int8_t)d[2 * i] * k, (float)(int8_t)d[2 * i + 1] * k);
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
        std::lock_guard<std::mutex> lk(gStateMu);
        gState[addr_] = st;
    }

    std::string addr_, why_;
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
DeviceInfo iqStreamDevice(const std::string& host, int port) {
    DeviceInfo d;
    d.kind = DeviceInfo::Native;
    d.board = "iqstream";
    const bool v6 = host.find(':') != std::string::npos;
    d.nativeArgs = (v6 ? "[" + host + "]" : host) + ":" + std::to_string(port);
    d.serial = d.nativeArgs;
    d.name = "IQ stream " + d.nativeArgs + " (network)";
    // the stream has the rate and the frequency: these only say that OnAir takes what comes
    d.minRateHz = 1e3; d.maxRateHz = 100e6;
    d.minFreqHz = 0; d.maxFreqHz = 281e12;
    d.gainMinDb = 0; d.gainMaxDb = kGainMaxDb;
    d.gainNote = "IQ stream: a digital gain, the samples times a factor (0 dB = as they arrive). The receiver's own gain is set in the program that sends the stream";
    return d;
}

std::unique_ptr<IqSource> makeIqStream(const DeviceInfo& d) { return std::make_unique<IqStreamSource>(d.nativeArgs); }

bool iqStreamProbe(const std::string& host, int port, int timeoutMs, std::string& err) {
    std::string e;
    const sock_t k = tcpConnect(host, port, timeoutMs, e);
    if (k == kBadSock) { err = e; return false; }
    sockShutdown(k);
    sockClose(k);
    return true;
}

} // namespace native

bool iqStreamState(const std::string& addr, IqStreamState& out) { return native::iqStreamStateOf(addr, out); }   // declared in dect2/net/netradio.h

} // namespace dect2
