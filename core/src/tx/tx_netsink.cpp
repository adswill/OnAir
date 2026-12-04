// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/tx/tx_netsink.h"
#include "dect2/tx/tx_iqstream.h"
#include "dect2/audio/audioout.h"
#include "../net/netcompat.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <thread>
#include <vector>
#ifndef _WIN32
#include <netdb.h>
#endif

namespace dect2 {

namespace {

// writes at the pace of the signal's own rate (nothing in a socket or a sound card ring does it for us)
struct Pacer {
    double rate = 1e6;
    std::chrono::steady_clock::time_point next;
    void start(double r) { rate = r > 0 ? r : 1e6; next = std::chrono::steady_clock::now(); }
    void wait(size_t n) {
        const auto now = std::chrono::steady_clock::now();
        if (next < now - std::chrono::milliseconds(200)) next = now;   // no catching up after a stall
        next += std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>((double)n / rate));
        std::this_thread::sleep_until(next);
    }
};

class NetTxSink : public TxSink {
public:
    explicit NetTxSink(const TxNetConfig& c) : cfg_(c) {}
    ~NetTxSink() override { close(); }
    bool open(const TxTune& t, std::string& err) override {
        rate_ = t.sampleRate > 0 ? t.sampleRate : 1e6;
        centre_ = txRadioHz(t);   // where the signal sits on the dial, as a radio would send it
        pace_.start(rate_);
        seq_ = 0;
        if (cfg_.counters) { cfg_.counters->samples = 0; cfg_.counters->clients = 0; cfg_.counters->rateHz = rate_; }
        if (cfg_.port < 1 || cfg_.port > 65535) { err = "the port must be 1 to 65535"; return false; }
        if (cfg_.udp) {
            netInit();
            to_ = {};
            to_.sin_family = AF_INET;
            to_.sin_port = htons((uint16_t)cfg_.port);
            if (inet_pton(AF_INET, cfg_.host.empty() ? "127.0.0.1" : cfg_.host.c_str(), &to_.sin_addr) != 1) {
                addrinfo hints{}, *res = nullptr;
                hints.ai_family = AF_INET; hints.ai_socktype = SOCK_DGRAM;
                if (getaddrinfo(cfg_.host.c_str(), nullptr, &hints, &res) != 0 || !res) { err = "the address \"" + cfg_.host + "\" was not found"; return false; }
                to_.sin_addr = ((sockaddr_in*)res->ai_addr)->sin_addr;
                freeaddrinfo(res);
            }
            sock_ = socket(AF_INET, SOCK_DGRAM, 0);
            if (sock_ == kBadSock) { err = "no UDP socket"; return false; }
            int big = 4 << 20;
            setsockopt(sock_, SOL_SOCKET, SO_SNDBUF, (const char*)&big, sizeof big);
            const unsigned char ttl = 4;
            if ((ntohl(to_.sin_addr.s_addr) >> 28) == 14) setsockopt(sock_, IPPROTO_IP, IP_MULTICAST_TTL, (const char*)&ttl, sizeof ttl);
        } else {
            TxIqStreamConfig c;
            c.enabled = true; c.port = cfg_.port; c.bindAddr = cfg_.host.empty() ? "127.0.0.1" : cfg_.host; c.packets = true; c.metaPort = false;
            std::string e;
            tcp_ = std::make_unique<TxIqStream>();
            if (!tcp_->start(c, rate_, centre_, cfg_.modeId, e)) { err = e; tcp_.reset(); return false; }
        }
        return true;
    }
    bool write(const cf32* x, size_t n, std::string&) override {
        if (cfg_.udp) {
            for (size_t off = 0; off < n; off += kTxNetPairsPerPacket) {
                pkt_.clear();
                txIqPacket(x + off, std::min(kTxNetPairsPerPacket, n - off), seq_++, rate_, centre_, pkt_);
                sockSendTo(sock_, pkt_.data(), pkt_.size(), to_);   // a datagram that is not taken is lost, like on the air: never an error
            }
        } else {
            tcp_->push(x, n);
            if (cfg_.counters) cfg_.counters->clients = tcp_->clients();
        }
        if (cfg_.counters) cfg_.counters->samples += n;
        pace_.wait(n);
        return true;
    }
    bool retune(const TxTune& t, std::string&) override { centre_ = txRadioHz(t); return true; }   // the next packets carry the new centre (UDP; TCP keeps the one it started with)
    void close() override {
        if (sock_ != kBadSock) { sockClose(sock_); sock_ = kBadSock; }
        tcp_.reset();
    }
    double sampleRate() const override { return rate_; }
    std::string name() const override { return cfg_.udp ? "network (UDP)" : "network (TCP)"; }
    bool takesIq() const override { return true; }
    bool basebandOnly() const override { return true; }
private:
    TxNetConfig cfg_;
    double rate_ = 1e6, centre_ = 0;
    Pacer pace_;
    sock_t sock_ = kBadSock;
    sockaddr_in to_{};
    std::unique_ptr<TxIqStream> tcp_;
    std::vector<uint8_t> pkt_;
    uint32_t seq_ = 0;
};

class AudioTxSink : public TxSink {
public:
    explicit AudioTxSink(const TxAudioConfig& c) : cfg_(c) {}
    ~AudioTxSink() override { close(); }
    bool open(const TxTune& t, std::string& err) override {
        rate_ = t.sampleRate > 0 ? t.sampleRate : 48000;
        out_ = std::make_unique<AudioOut>();
        out_->setDevice(cfg_.device);
        if (!out_->start((int)std::lround(rate_), 2)) { err = "the sound card could not be opened at " + std::to_string((int)std::lround(rate_)) + " Hz (try 48000 Hz or another device)"; out_.reset(); return false; }
        out_->setStartThreshold((int)(rate_ * 0.05));
        if (cfg_.counters) { cfg_.counters->samples = 0; cfg_.counters->rateHz = rate_; }
        return true;
    }
    bool write(const cf32* x, size_t n, std::string&) override {
        buf_.resize(n * 2);
        const float g = std::max(0.f, std::min(1.f, cfg_.level));
        for (size_t i = 0; i < n; i++) {
            const float l = std::max(-1.f, std::min(1.f, x[i].real() * g));
            const float r = cfg_.mono ? l : std::max(-1.f, std::min(1.f, x[i].imag() * g));
            buf_[2 * i] = l; buf_[2 * i + 1] = r;
        }
        size_t done = 0;
        while (done < n) {   // the ring takes what fits; the sound card's own clock is the pace
            const int room = (int)(rate_ * 0.4) - out_->bufferedFrames();
            if (room <= 0) { std::this_thread::sleep_for(std::chrono::milliseconds(4)); continue; }
            const int m = (int)std::min<size_t>(n - done, (size_t)room);
            out_->write(buf_.data() + 2 * done, m);
            done += (size_t)m;
        }
        if (cfg_.counters) cfg_.counters->samples += n;
        return true;
    }
    void close() override { if (out_) { out_->stop(); out_.reset(); } }
    double sampleRate() const override { return rate_; }
    std::string name() const override { return "sound card"; }
    bool basebandOnly() const override { return true; }
    bool takesIq() const override { return false; }   // the mode's tuning offset is a radio's: the cable carries the signal as made
private:
    TxAudioConfig cfg_;
    double rate_ = 48000;
    std::unique_ptr<AudioOut> out_;
    std::vector<float> buf_;
};

} // namespace

std::unique_ptr<TxSink> makeNetTxSink(const TxNetConfig& c) { return std::make_unique<NetTxSink>(c); }
std::unique_ptr<TxSink> makeAudioTxSink(const TxAudioConfig& c) { return std::make_unique<AudioTxSink>(c); }

} // namespace dect2
