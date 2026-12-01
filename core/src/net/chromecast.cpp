// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Cast to a Chromecast (Cast v2). See dect2/net/chromecast.h.
#include "dect2/net/chromecast.h"
#include "dect2/net/swarm_net.h"
#include "dect2/common/diag.h"
#include "netcompat.h"
#include "tls_conn.h"
#include <algorithm>
#include <chrono>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#ifndef _WIN32
#include <fcntl.h>
#endif

namespace dect2::cast {
const char* const kCcAppDefaultMedia = "CC1AD845";
namespace {
constexpr const char* kNsConn = "urn:x-cast:com.google.cast.tp.connection";
constexpr const char* kNsBeat = "urn:x-cast:com.google.cast.tp.heartbeat";
constexpr const char* kNsRecv = "urn:x-cast:com.google.cast.receiver";
constexpr const char* kNsMedia = "urn:x-cast:com.google.cast.media";

void putVarint(std::string& o, uint64_t v) { while (v >= 0x80) { o += (char)(v | 0x80); v >>= 7; } o += (char)v; }
void putStr(std::string& o, int field, const std::string& s) { o += (char)(field << 3 | 2); putVarint(o, s.size()); o += s; }
bool getVarint(const std::string& b, size_t& p, uint64_t& v) {
    v = 0;
    for (int sh = 0; sh < 64 && p < b.size(); sh += 7) { const uint8_t c = (uint8_t)b[p++]; v |= (uint64_t)(c & 0x7F) << sh; if (!(c & 0x80)) return true; }
    return false;
}
std::string jsonEsc(const std::string& s) {
    std::string o;
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += (char)c; }
        else if (c < 0x20) { char b[8]; snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += (char)c;
    }
    return o;
}
// value of "key":"..." at or after `from`
bool jsonStr(const std::string& j, const std::string& key, size_t from, std::string& out) {
    const std::string k = "\"" + key + "\"";
    size_t p = j.find(k, from);
    if (p == std::string::npos) return false;
    p += k.size();
    while (p < j.size() && (j[p] == ' ' || j[p] == ':')) p++;
    if (p >= j.size() || j[p] != '"') return false;
    size_t e = ++p;
    while (e < j.size() && j[e] != '"') { if (j[e] == '\\') e++; e++; }
    if (e >= j.size()) return false;
    out = j.substr(p, e - p);
    return true;
}
int64_t nowMs() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
bool waitReadable(sock_t s, int ms) {
    fd_set r; FD_ZERO(&r); FD_SET(s, &r);
    timeval tv{ms / 1000, (ms % 1000) * 1000};
    return select((int)s + 1, &r, nullptr, nullptr, &tv) > 0;
}

// ---- mDNS ----
struct Rd {
    const unsigned char* d; size_t n;
    bool u16(size_t& p, unsigned& v) const { if (p + 2 > n) return false; v = d[p] << 8 | d[p + 1]; p += 2; return true; }
    // a domain name, following compression pointers (bounded)
    bool name(size_t& p, std::string& out) const {
        out.clear();
        size_t q = p; bool jumped = false; int hops = 0;
        while (true) {
            if (q >= n) return false;
            const unsigned c = d[q];
            if (c == 0) { q++; break; }
            if ((c & 0xC0) == 0xC0) {
                if (q + 1 >= n || ++hops > 16) return false;
                const size_t t = (c & 0x3F) << 8 | d[q + 1];
                if (!jumped) p = q + 2;
                jumped = true; q = t;
                continue;
            }
            if (c & 0xC0 || q + 1 + c > n || out.size() > 255) return false;
            if (!out.empty()) out += '.';
            out.append((const char*)d + q + 1, c);
            q += 1 + c;
        }
        if (!jumped) p = q;
        return true;
    }
};
}   // namespace

std::string encodeCastMessage(const CastMsg& m) {
    std::string o;
    o.append("\x08\x00", 2);           // protocol_version = CASTV2_1_0
    putStr(o, 2, m.src); putStr(o, 3, m.dst); putStr(o, 4, m.ns);
    o.append("\x28\x00", 2);           // payload_type = STRING
    putStr(o, 6, m.payload);
    return o;
}
bool decodeCastMessage(const std::string& b, CastMsg& out) {
    CastMsg m; size_t p = 0; bool pay = false;
    while (p < b.size()) {
        uint64_t key, v;
        if (!getVarint(b, p, key)) return false;
        const unsigned f = (unsigned)(key >> 3), wt = key & 7;
        if (wt == 0) { if (!getVarint(b, p, v)) return false; if (f == 5 && v != 0) return false; }
        else if (wt == 2) {
            if (!getVarint(b, p, v) || v > b.size() - p) return false;
            const std::string s = b.substr(p, (size_t)v); p += (size_t)v;
            if (f == 2) m.src = s; else if (f == 3) m.dst = s; else if (f == 4) m.ns = s; else if (f == 6) { m.payload = s; pay = true; }
        } else return false;
    }
    if (!pay) return false;
    out = m;
    return true;
}
std::string frameCastMessage(const CastMsg& m) {
    const std::string p = encodeCastMessage(m);
    std::string o;
    o += (char)(p.size() >> 24); o += (char)(p.size() >> 16); o += (char)(p.size() >> 8); o += (char)p.size();
    return o + p;
}

std::string buildMdnsQuery() {
    std::string q("\0\0\0\0\0\1\0\0\0\0\0\0", 12);
    for (const char* l : {"_googlecast", "_tcp", "local"}) { q += (char)strlen(l); q += l; }
    q += '\0';
    q += std::string("\0\x0c\0\x01", 4);   // PTR, IN
    return q;
}

bool parseMdnsResponse(const unsigned char* d, size_t n, std::vector<CcDevice>& out, bool allowLoopback) {
    if (n < 12 || !(d[2] & 0x80)) return false;   // a response
    Rd r{d, n};
    size_t p = 4;
    unsigned qd, an, ns, ar;
    if (!r.u16(p, qd) || !r.u16(p, an) || !r.u16(p, ns) || !r.u16(p, ar)) return false;
    for (unsigned i = 0; i < qd; i++) { std::string nm; unsigned t; if (!r.name(p, nm) || !r.u16(p, t) || !r.u16(p, t)) return false; }
    std::set<std::string> insts;
    std::map<std::string, std::pair<std::string, int>> srv;   // instance -> host, port
    std::map<std::string, std::map<std::string, std::string>> txt;
    std::map<std::string, std::string> addr;                  // host -> ipv4
    const unsigned total = an + ns + ar;
    for (unsigned i = 0; i < total && i < 256; i++) {
        std::string nm; unsigned type, cls, hi, lo, len;
        if (!r.name(p, nm) || !r.u16(p, type) || !r.u16(p, cls) || !r.u16(p, hi) || !r.u16(p, lo) || !r.u16(p, len) || len > n - p) break;
        const size_t end = p + len;
        if (type == 12) { std::string t; size_t q = p; if (r.name(q, t) && nm == "_googlecast._tcp.local") insts.insert(t); }
        else if (type == 33 && len >= 6) { unsigned port; size_t q = p + 4; std::string t; if (r.u16(q, port) && r.name(q, t)) srv[nm] = {t, (int)port}; }
        else if (type == 16) {
            size_t q = p;
            while (q < end) { const size_t l = d[q++]; if (q + l > end) break; const std::string kv((const char*)d + q, l); q += l; const size_t e = kv.find('='); if (e != std::string::npos) txt[nm][kv.substr(0, e)] = kv.substr(e + 1); }
        } else if (type == 1 && len == 4) { char b[20]; snprintf(b, sizeof b, "%u.%u.%u.%u", d[p], d[p + 1], d[p + 2], d[p + 3]); addr[nm] = b; }
        p = end;
    }
    bool any = false;
    for (const auto& inst : insts) {
        auto s = srv.find(inst);
        if (s == srv.end()) continue;
        auto a = addr.find(s->second.first);
        if (a == addr.end()) continue;
        in_addr ia;
        if (inet_pton(AF_INET, a->second.c_str(), &ia) != 1) continue;
        const uint32_t ip = ntohl(ia.s_addr);
        if (!((ip >> 24) == 127 ? allowLoopback : swarm::isPrivateIpv4(ip))) continue;
        CcDevice c;
        c.host = a->second; c.port = s->second.second;
        auto& t = txt[inst];
        c.name = t.count("fn") ? t["fn"] : inst.substr(0, inst.find("._googlecast"));
        c.id = t["id"]; c.model = t["md"];
        out.push_back(c); any = true;
    }
    return any;
}

std::string ccConnectPayload() { return "{\"type\":\"CONNECT\"}"; }
std::string ccLaunchPayload(int id) { return "{\"type\":\"LAUNCH\",\"appId\":\"" + std::string(kCcAppDefaultMedia) + "\",\"requestId\":" + std::to_string(id) + "}"; }
std::string ccLoadPayload(int id, const std::string& url, const std::string& ct, const std::string& title, const std::string& sid) {
    return "{\"type\":\"LOAD\",\"requestId\":" + std::to_string(id) + ",\"sessionId\":\"" + jsonEsc(sid) + "\",\"autoplay\":true,\"currentTime\":0,\"media\":{\"contentId\":\"" +
           jsonEsc(url) + "\",\"contentType\":\"" + jsonEsc(ct) + "\",\"streamType\":\"LIVE\",\"metadata\":{\"metadataType\":0,\"title\":\"" + jsonEsc(title) + "\"}}}";
}
std::string ccStopPayload(int id, const std::string& sid) { return "{\"type\":\"STOP\",\"requestId\":" + std::to_string(id) + ",\"sessionId\":\"" + jsonEsc(sid) + "\"}"; }
bool ccParseStatus(const std::string& j, std::string& tid, std::string& sid) {
    const size_t a = j.find("\"appId\":\"" + std::string(kCcAppDefaultMedia) + "\"");
    if (a == std::string::npos) return false;
    return jsonStr(j, "transportId", a, tid) && jsonStr(j, "sessionId", a, sid);
}

// ---- the connection ----
struct Chromecaster::Impl {
    mutable std::mutex mu;
    std::vector<CcDevice> found;
    std::atomic<bool> busy{false}, live{false}, quit{false};
    std::thread th, beat;
    sock_t fd = kBadSock;
    tls::Ctx* ctx = nullptr;
    tls::Conn* conn = nullptr;
    std::string transport, session;
    int reqId = 10;
    std::mutex wmu;

    long rd(void* b, size_t n) { return conn ? tls::read(conn, b, n) : (long)sockRecv(fd, b, n); }
    bool wr(const std::string& s) {
        std::lock_guard<std::mutex> g(wmu);
        size_t off = 0;
        while (off < s.size()) { const long k = conn ? tls::write(conn, s.data() + off, s.size() - off) : (long)sockSend(fd, s.data() + off, s.size() - off); if (k <= 0) return false; off += (size_t)k; }
        return true;
    }
    bool send(const char* ns, const std::string& dst, const std::string& payload) { return wr(frameCastMessage({"sender-0", dst, ns, payload})); }
    // one message within ms, false on timeout / closed / bad
    bool recvMsg(CastMsg& m, int ms, bool& closed) {
        closed = false;
        const int64_t end = nowMs() + ms;
        std::string buf;
        size_t need = 4;
        while (true) {
            while (buf.size() < need) {
                if (!(conn && tls::pending(conn)) && !waitReadable(fd, (int)std::max<int64_t>(1, end - nowMs()))) return false;
                char t[4096];
                const long k = rd(t, std::min(need - buf.size(), sizeof t));
                if (k <= 0) { closed = true; return false; }
                buf.append(t, (size_t)k);
                if (nowMs() > end + 5000) return false;
            }
            if (need == 4) {
                need = 4 + ((size_t)(uint8_t)buf[0] << 24 | (size_t)(uint8_t)buf[1] << 16 | (size_t)(uint8_t)buf[2] << 8 | (uint8_t)buf[3]);
                if (need > 4 + 65536) { closed = true; return false; }
                continue;
            }
            return decodeCastMessage(buf.substr(4), m);
        }
    }
    void closeAll() {
        if (conn) { tls::close(conn); conn = nullptr; }
        if (ctx) { tls::freeCtx(ctx); ctx = nullptr; }
        if (fd != kBadSock) { sockClose(fd); fd = kBadSock; }
    }
    void endSession() {
        quit = true;
        if (beat.joinable()) beat.join();
        closeAll();
        live = false;
    }
    bool open(const CcDevice& d, bool plain, std::string& err) {
        netInit();
        in_addr ia;
        if (inet_pton(AF_INET, d.host.c_str(), &ia) != 1) { err = "bad device address"; return false; }
        fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd == kBadSock) { err = "no socket"; return false; }
        sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons((uint16_t)d.port); a.sin_addr = ia;
#ifdef _WIN32
        u_long nb = 1; ioctlsocket(fd, FIONBIO, &nb);
#else
        fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
#endif
        int rc = ::connect(fd, (sockaddr*)&a, sizeof a);
        if (rc != 0) {
            fd_set w; FD_ZERO(&w); FD_SET(fd, &w); timeval tv{4, 0};
            if (select((int)fd + 1, nullptr, &w, nullptr, &tv) <= 0) { closeAll(); err = d.name + " did not answer"; return false; }
        }
#ifdef _WIN32
        nb = 0; ioctlsocket(fd, FIONBIO, &nb);
#else
        fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) & ~O_NONBLOCK);
#endif
#ifdef _WIN32
        DWORD to = 5000;   // Windows reads these options as a DWORD of milliseconds, not a timeval
#else
        timeval to{5, 0};
#endif
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, (const char*)&to, sizeof to);
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, (const char*)&to, sizeof to);
        if (!plain) {
            // A Chromecast's certificate is signed by Google's device CA for that one device, not by a public CA: it cannot be checked against the system store
            ctx = tls::makeClientCtx(err, true);
            if (!ctx) { closeAll(); return false; }
            conn = tls::connect(ctx, fd, d.host, err);
            if (!conn) { closeAll(); return false; }
        }
        return true;
    }
    bool start(const CcDevice& d, const std::string& url, const std::string& ct, const std::string& title, bool plain, std::string& err) {
        if (!plain && !tls::available()) { err = "This build has no TLS library, so it cannot talk to a Chromecast."; return false; }
        if (!open(d, plain, err)) return false;
        quit = false; transport.clear(); session.clear();
        CastMsg m; bool closed = false;
        if (!send(kNsConn, "receiver-0", ccConnectPayload()) || !send(kNsRecv, "receiver-0", ccLaunchPayload(1))) { err = d.name + " closed the connection"; closeAll(); return false; }
        const int64_t t1 = nowMs() + 12000;
        while (transport.empty() && nowMs() < t1) {
            if (!recvMsg(m, 2000, closed)) { if (closed) break; continue; }
            if (m.ns == kNsBeat && m.payload.find("\"PING\"") != std::string::npos) send(kNsBeat, m.src, "{\"type\":\"PONG\"}");
            else if (m.ns == kNsRecv) {
                if (m.payload.find("LAUNCH_ERROR") != std::string::npos) { err = d.name + " could not start its media player"; closeAll(); return false; }
                ccParseStatus(m.payload, transport, session);
            }
        }
        if (transport.empty()) { err = d.name + " did not start its media player"; DIAG(514735, "The Chromecast %s did not report the media receiver after LAUNCH.", d.name.c_str()); closeAll(); return false; }
        if (!send(kNsConn, transport, ccConnectPayload()) || !send(kNsMedia, transport, ccLoadPayload(2, url, ct, title, session))) { err = d.name + " closed the connection"; closeAll(); return false; }
        bool ok = false;
        const int64_t t2 = nowMs() + 10000;
        while (!ok && nowMs() < t2) {
            if (!recvMsg(m, 2000, closed)) { if (closed) break; continue; }
            if (m.ns == kNsBeat && m.payload.find("\"PING\"") != std::string::npos) send(kNsBeat, m.src, "{\"type\":\"PONG\"}");
            else if (m.ns == kNsMedia) {
                if (m.payload.find("LOAD_FAILED") != std::string::npos || m.payload.find("LOAD_CANCELLED") != std::string::npos || m.payload.find("INVALID_") != std::string::npos) {
                    err = d.name + " could not play this stream"; DIAG(514737, "The Chromecast %s refused the stream address (%s).", d.name.c_str(), m.payload.substr(0, 80).c_str()); closeAll(); return false;
                }
                if (m.payload.find("MEDIA_STATUS") != std::string::npos) ok = true;
            }
        }
        if (!ok) { err = d.name + " did not start playing"; closeAll(); return false; }
        live = true;
        if (!kBrowserNoNet) beat = std::thread([this] {   // heartbeat: ping every 5 s, answer its pings, until stop
            int64_t next = nowMs() + 5000;
            while (!quit) {
                CastMsg x; bool cl = false;
                if (recvMsg(x, 500, cl)) { if (x.ns == kNsBeat && x.payload.find("\"PING\"") != std::string::npos) send(kNsBeat, x.src, "{\"type\":\"PONG\"}"); }
                else if (cl) { live = false; return; }
                if (nowMs() >= next) { next = nowMs() + 5000; if (!send(kNsBeat, "receiver-0", "{\"type\":\"PING\"}")) { live = false; return; } }
            }
        });
        return true;
    }
    void search() {
        std::vector<CcDevice> out;
        std::set<std::string> seen;
        netInit();
        const auto ifs = swarm::privateInterfaces();
        sock_t s = socket(AF_INET, SOCK_DGRAM, 0);
        if (s != kBadSock && !ifs.empty()) {
            const std::string q = buildMdnsQuery();
            for (auto& f : ifs) {
                in_addr ia; ia.s_addr = htonl(f.ip);
                if (setsockopt(s, IPPROTO_IP, IP_MULTICAST_IF, (const char*)&ia, sizeof ia) != 0) continue;
                unsigned char ttl = 1; setsockopt(s, IPPROTO_IP, IP_MULTICAST_TTL, (const char*)&ttl, sizeof ttl);
                sockaddr_in to{}; to.sin_family = AF_INET; to.sin_port = htons(5353); inet_pton(AF_INET, "224.0.0.251", &to.sin_addr);
                sockSendTo(s, q.data(), q.size(), to);
            }
            const int64_t end = nowMs() + 3000;
            while (nowMs() < end && seen.size() < 32) {
                if (!waitReadable(s, (int)std::max<int64_t>(1, end - nowMs()))) break;
                unsigned char b[4096]; sockaddr_in from{}; socklen_t fl = sizeof from;
#ifdef _WIN32
                int n = recvfrom(s, (char*)b, (int)sizeof b, 0, (sockaddr*)&from, &fl);
#else
                ssize_t n = recvfrom(s, b, sizeof b, 0, (sockaddr*)&from, &fl);
#endif
                if (n <= 0) continue;
                std::vector<CcDevice> v;
                if (!parseMdnsResponse(b, (size_t)n, v)) continue;
                for (auto& c : v) if (seen.insert(c.host + ":" + std::to_string(c.port)).second) out.push_back(c);
            }
        }
        if (s != kBadSock) sockClose(s);
        std::lock_guard<std::mutex> g(mu);
        found = out;
        busy = false;
    }
};

Chromecaster::Chromecaster() : p_(new Impl) {}
Chromecaster::~Chromecaster() { stop(); if (p_->th.joinable()) p_->th.join(); }
bool Chromecaster::available() { return tls::available(); }
void Chromecaster::discover() {
    if (p_->busy.exchange(true)) return;
    if (p_->th.joinable()) p_->th.join();
    if (!kBrowserNoNet) p_->th = std::thread([this] { p_->search(); });
}
bool Chromecaster::searching() const { return p_->busy; }
std::vector<CcDevice> Chromecaster::devices() const { std::lock_guard<std::mutex> g(p_->mu); return p_->found; }
bool Chromecaster::play(const CcDevice& d, const std::string& url, const std::string& ct, const std::string& title, std::string& err) {
    stop();
    return p_->start(d, url, ct, title, plainForTest, err);
}
void Chromecaster::stop() {
    if (!p_->live && p_->fd == kBadSock) return;
    if (p_->live && !p_->transport.empty()) {
        p_->send(kNsRecv, "receiver-0", ccStopPayload(p_->reqId++, p_->session));
    }
    p_->endSession();
}
bool Chromecaster::playing() const { return p_->live; }

}   // namespace dect2::cast
