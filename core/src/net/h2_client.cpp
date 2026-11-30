// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "h2_client.h"
#include "netcompat.h"
#include "tcp_client.h"
#include "tls_conn.h"
#include <algorithm>
#include <cstring>

namespace dect2::h2 {

void appendFrame(std::vector<uint8_t>& out, uint8_t type, uint8_t flags, uint32_t stream, const uint8_t* p, size_t n) {
    out.push_back((uint8_t)(n >> 16)); out.push_back((uint8_t)(n >> 8)); out.push_back((uint8_t)n);
    out.push_back(type); out.push_back(flags);
    stream &= 0x7FFFFFFFu;
    out.push_back((uint8_t)(stream >> 24)); out.push_back((uint8_t)(stream >> 16)); out.push_back((uint8_t)(stream >> 8)); out.push_back((uint8_t)stream);
    if (n) out.insert(out.end(), p, p + n);
}

size_t parseFrame(const uint8_t* b, size_t n, Frame& f) {
    if (n < 9) return 0;
    const size_t len = ((size_t)b[0] << 16) | ((size_t)b[1] << 8) | b[2];
    if (len > kMaxFrame) return (size_t)-1;
    if (n < 9 + len) return 0;
    f.type = b[3]; f.flags = b[4];
    f.stream = (((uint32_t)b[5] << 24) | ((uint32_t)b[6] << 16) | ((uint32_t)b[7] << 8) | b[8]) & 0x7FFFFFFFu;
    f.payload.assign(b + 9, b + 9 + len);
    return 9 + len;
}

void hpackInt(std::vector<uint8_t>& out, uint8_t first, int prefixBits, uint32_t v) {
    const uint32_t mx = (1u << prefixBits) - 1;
    if (v < mx) { out.push_back((uint8_t)(first | v)); return; }
    out.push_back((uint8_t)(first | mx));
    v -= mx;
    while (v >= 128) { out.push_back((uint8_t)(v % 128 + 128)); v /= 128; }
    out.push_back((uint8_t)v);
}

void hpackLiteral(std::vector<uint8_t>& out, uint8_t kind, uint32_t nameIndex, const std::string& name, const std::string& value) {
    const int prefix = kind == 0x40 ? 6 : 4;
    hpackInt(out, kind, prefix, nameIndex);
    if (nameIndex == 0) { hpackInt(out, 0, 7, (uint32_t)name.size()); out.insert(out.end(), name.begin(), name.end()); }
    hpackInt(out, 0, 7, (uint32_t)value.size());
    out.insert(out.end(), value.begin(), value.end());
}

std::vector<uint8_t> grpcRequestHeaders(const std::string& authority, const std::string& path) {
    std::vector<uint8_t> h;
    hpackLiteral(h, 0x00, 0, ":method", "POST");
    hpackLiteral(h, 0x00, 0, ":scheme", "https");
    hpackLiteral(h, 0x00, 0, ":path", path);
    hpackLiteral(h, 0x00, 0, ":authority", authority);
    hpackLiteral(h, 0x00, 0, "content-type", "application/grpc");
    hpackLiteral(h, 0x00, 0, "te", "trailers");
    hpackLiteral(h, 0x00, 0, "user-agent", "onair-grpc/1");
    return h;
}

struct Client::Impl {
    sock_t s = kBadSock;
    tls::Ctx* ctx = nullptr;
    tls::Conn* tc = nullptr;
    std::vector<uint8_t> rx;
    std::string host;
    int64_t connWin = 65535, streamWin = 65535;
    uint32_t peerMaxFrame = 16384, initialWin = 65535;
    bool streamOpen = false, ended = false;
    std::string endReason;
    bool sendAll(const std::vector<uint8_t>& v) { size_t o = 0; while (o < v.size()) { const long k = tls::write(tc, v.data() + o, v.size() - o); if (k <= 0) return false; o += (size_t)k; } return true; }
    void handle(const Frame& f) {
        switch (f.type) {
        case kSettings:
            if (f.flags & kAck) break;
            for (size_t i = 0; i + 6 <= f.payload.size(); i += 6) {
                const uint16_t id = (uint16_t)((f.payload[i] << 8) | f.payload[i + 1]);
                const uint32_t v = ((uint32_t)f.payload[i + 2] << 24) | ((uint32_t)f.payload[i + 3] << 16) | ((uint32_t)f.payload[i + 4] << 8) | f.payload[i + 5];
                if (id == 4) { streamWin += (int64_t)v - (int64_t)initialWin; initialWin = v; }
                else if (id == 5 && v >= 16384 && v <= kMaxFrame) peerMaxFrame = v;
            }
            { std::vector<uint8_t> a; appendFrame(a, kSettings, kAck, 0, nullptr, 0); sendAll(a); }
            break;
        case kPing:
            if (!(f.flags & kAck) && f.payload.size() == 8) { std::vector<uint8_t> a; appendFrame(a, kPing, kAck, 0, f.payload.data(), 8); sendAll(a); }
            break;
        case kWindowUpdate:
            if (f.payload.size() == 4) {
                const int64_t inc = (int64_t)((((uint32_t)f.payload[0] << 24) | ((uint32_t)f.payload[1] << 16) | ((uint32_t)f.payload[2] << 8) | f.payload[3]) & 0x7FFFFFFFu);
                if (f.stream == 0) connWin += inc; else if (f.stream == 1) streamWin += inc;
            }
            break;
        case kGoaway: ended = true; endReason = "the server closed the connection (GOAWAY)"; break;
        case kRstStream: if (f.stream == 1) { ended = true; endReason = "the server reset the call"; } break;
        case kHeaders: case kData:
            if (f.stream == 1 && (f.flags & kEndStream)) { ended = true; endReason = "the server ended the call"; }
            break;
        default: break;
        }
    }
};

Client::Client() : p_(new Impl) {}
Client::~Client() { close(); delete p_; }
bool Client::streamEnded() const { return p_->ended; }

bool Client::open(const std::string& host, int port, std::string& err) {
    close();
    netInit();
    Impl& d = *p_;
    d = Impl();
    d.host = host;
    d.s = tcpConnect(host, port, 8000, err);
    if (d.s == kBadSock) return false;
    sockRecvTimeout(d.s, 100);
    d.ctx = tls::makeClientCtx(err);
    if (!d.ctx) { close(); return false; }
    d.tc = tls::connect(d.ctx, d.s, host, err, true);
    if (!d.tc) { close(); return false; }
    std::vector<uint8_t> o;
    static const char kPreface[] = "PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n";
    o.insert(o.end(), kPreface, kPreface + 24);
    const uint8_t st[] = {0, 2, 0, 0, 0, 0,   // ENABLE_PUSH = 0
                          0, 3, 0, 0, 0, 8};  // MAX_CONCURRENT_STREAMS = 8
    appendFrame(o, kSettings, 0, 0, st, sizeof st);
    const uint8_t wu[] = {0, 0xFF, 0, 0};      // connection window +16.7 MB: we never expect much from the server, this keeps its replies from stalling
    appendFrame(o, kWindowUpdate, 0, 0, wu, 4);
    if (!d.sendAll(o)) { err = "could not send the HTTP/2 preface"; close(); return false; }
    return true;
}

bool Client::beginStream(const std::string& path, std::string& err) {
    Impl& d = *p_;
    std::vector<uint8_t> o;
    const std::vector<uint8_t> hb = grpcRequestHeaders(d.host, path);
    appendFrame(o, kHeaders, kEndHeaders, 1, hb.data(), hb.size());
    if (!d.sendAll(o)) { err = "could not send the request headers"; return false; }
    d.streamOpen = true;
    return true;
}

bool Client::sendData(const uint8_t* p, size_t n, std::string& err) {
    Impl& d = *p_;
    if (!d.streamOpen || d.ended) { err = "no open call"; return false; }
    if ((int64_t)n > d.connWin || (int64_t)n > d.streamWin) { err = "the server's flow-control window is full"; return false; }
    std::vector<uint8_t> o;
    for (size_t i = 0; i < n;) {
        const size_t k = std::min<size_t>(n - i, d.peerMaxFrame);
        appendFrame(o, kData, 0, 1, p + i, k);
        i += k;
    }
    d.connWin -= (int64_t)n; d.streamWin -= (int64_t)n;
    if (!d.sendAll(o)) { err = "could not send (the connection is gone)"; return false; }
    return true;
}

bool Client::pump(int waitMs, std::string& err) {
    Impl& d = *p_;
    if (!d.tc) { err = "not connected"; return false; }
    bool ready = tls::pending(d.tc);
    if (!ready && waitMs > 0) {
        fd_set rd; FD_ZERO(&rd); FD_SET(d.s, &rd);
        timeval tv{waitMs / 1000, (waitMs % 1000) * 1000};
        ready = select((int)d.s + 1, &rd, nullptr, nullptr, &tv) > 0;
    }
    if (ready) {
        uint8_t buf[8192];
        const long k = tls::read(d.tc, buf, sizeof buf);
        if (k == 0) { err = "the server closed the connection"; return false; }
        if (k > 0) d.rx.insert(d.rx.end(), buf, buf + k);
    }
    size_t off = 0;
    for (;;) {
        Frame f;
        const size_t u = parseFrame(d.rx.data() + off, d.rx.size() - off, f);
        if (u == (size_t)-1) { err = "the server sent an oversized HTTP/2 frame"; return false; }
        if (u == 0) break;
        off += u;
        d.handle(f);
    }
    d.rx.erase(d.rx.begin(), d.rx.begin() + (long)off);
    if (d.ended) { err = d.endReason; return false; }
    return true;
}

void Client::close() {
    Impl& d = *p_;
    if (d.tc) { tls::close(d.tc); d.tc = nullptr; }
    if (d.ctx) { tls::freeCtx(d.ctx); d.ctx = nullptr; }
    if (d.s != kBadSock) { sockClose(d.s); d.s = kBadSock; }
}

}  // namespace dect2::h2
