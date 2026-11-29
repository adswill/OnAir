// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// NTRIP client (dect2/gnss/ntrip.h) against a fake caster thread on 127.0.0.1: source table fetch (v1 and v2), "ICY 200 OK" stream, HTTP/1.1 chunked
// stream, the authorisation header, GGA upload format and timing, refusal, and stop() returning promptly. Also the Dechunker alone.
#include "dect2/gnss/ntrip.h"
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
using SockT = SOCKET;
static const SockT kNone = INVALID_SOCKET;
static void closeSock(SockT s) { closesocket(s); }
#else
#include <arpa/inet.h>
#include <csignal>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
using SockT = int;
static const SockT kNone = -1;
static void closeSock(SockT s) { close(s); }
#endif

using namespace dect2;
using Clock = std::chrono::steady_clock;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

static void sleepMs(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
static double since(Clock::time_point t) { return std::chrono::duration<double>(Clock::now() - t).count(); }

// ------------------------------------------------------------------------------------------------------------------------------ fake caster
struct Caster {
    SockT ls = kNone;
    int port = 0;
    std::thread th;
    std::atomic<bool> quit{false};
    std::function<void(SockT, const std::string&)> handler;   // gets the connection and the request head
    std::mutex mu;
    std::vector<std::string> requests;

    bool start(std::function<void(SockT, const std::string&)> h) {
#ifdef _WIN32
        WSADATA w; WSAStartup(MAKEWORD(2, 2), &w);
#else
        signal(SIGPIPE, SIG_IGN);
#endif
        handler = std::move(h);
        ls = socket(AF_INET, SOCK_STREAM, 0);
        if (ls == kNone) return false;
        sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = 0; inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
        if (bind(ls, (sockaddr*)&a, sizeof a) != 0 || listen(ls, 4) != 0) return false;
        socklen_t n = sizeof a;
        getsockname(ls, (sockaddr*)&a, &n);
        port = ntohs(a.sin_port);
        th = std::thread([this] {
            while (!quit) {
                if (!readable(ls, 50)) continue;
                SockT c = accept(ls, nullptr, nullptr);
                if (c == kNone) continue;
                std::string head;
                const auto t0 = Clock::now();
                while (head.find("\r\n\r\n") == std::string::npos && since(t0) < 3.0) {
                    if (!readable(c, 50)) continue;
                    char b[1024];
                    const int k = (int)recv(c, b, sizeof b, 0);
                    if (k <= 0) break;
                    head.append(b, (size_t)k);
                }
                { std::lock_guard<std::mutex> lk(mu); requests.push_back(head); }
                handler(c, head);
                closeSock(c);
            }
        });
        return true;
    }
    ~Caster() { quit = true; if (th.joinable()) th.join(); if (ls != kNone) closeSock(ls); }

    static bool readable(SockT s, int ms) {
        fd_set rd; FD_ZERO(&rd); FD_SET(s, &rd);
        timeval tv{0, ms * 1000};
#ifdef _WIN32
        return select(0, &rd, nullptr, nullptr, &tv) > 0;
#else
        return select(s + 1, &rd, nullptr, nullptr, &tv) > 0;
#endif
    }
    static bool put(SockT s, const std::string& d) {
        size_t o = 0;
        while (o < d.size()) {
#ifdef MSG_NOSIGNAL
            const int k = (int)send(s, d.data() + o, d.size() - o, MSG_NOSIGNAL);
#else
            const int k = (int)send(s, d.data() + o, (int)(d.size() - o), 0);
#endif
            if (k <= 0) return false;
            o += (size_t)k;
        }
        return true;
    }
    std::string lastRequest() { std::lock_guard<std::mutex> lk(mu); return requests.empty() ? std::string() : requests.back(); }
};

static ntrip::Config cfgFor(const Caster& c) {
    ntrip::Config k;
    k.host = "127.0.0.1"; k.port = c.port; k.mountpoint = "TEST1"; k.user = "u"; k.password = "p";
    k.connectTimeoutMs = 3000; k.ggaIntervalS = 0;
    return k;
}
static bool has(const std::string& s, const char* sub) { return s.find(sub) != std::string::npos; }

static const char* kTable =
    "CAS;caster.example;2101;Example;Op;0;DEU;50.0;8.0;http://x\r\n"
    "NET;EXNET;Op;B;N;http://x;http://x;none;none\r\n"
    "STR;TEST1;Town;RTCM 3.2;1004(1),1005(10),1012(1);2;GPS+GLO;EXNET;DEU;50.10;8.60;0;0;Trimble;none;B;N;4800;misc\r\n"
    "STR;VRS1;City;RTCM 3.3;1077(1),1087(1);2;GPS+GLO+GAL;EXNET;DEU;50.50;8.20;1;1;Leica;none;B;Y;9600;\r\n"
    "garbage line\r\n"
    "ENDSOURCETABLE\r\n";

// a well-formed 1005 frame
static std::vector<uint8_t> frame1005(int id) {
    std::vector<uint8_t> p(19, 0);
    p[0] = (uint8_t)(1005 >> 4); p[1] = (uint8_t)((1005 & 15) << 4 | ((id >> 8) & 15)); p[2] = (uint8_t)id;
    return dect2::rtcm::frame(p);
}
static std::string str(const std::vector<uint8_t>& v) { return std::string((const char*)v.data(), v.size()); }

// ------------------------------------------------------------------------------------------------------------------------------ tests
static void testDechunker() {
    const std::string wire = "5\r\nhello\r\n6;ext=1\r\n world\r\n0\r\nX-T: 1\r\n\r\n";
    for (size_t step : {(size_t)1, (size_t)2, (size_t)3, wire.size()}) {
        ntrip::Dechunker d; std::string out;
        for (size_t i = 0; i < wire.size(); i += step) d.feed((const uint8_t*)wire.data() + i, std::min(step, wire.size() - i), out);
        CHECK(out == "hello world" && d.ok() && d.done());
    }
    ntrip::Dechunker bad; std::string o;
    const std::string w = "zz\r\nabc";
    bad.feed((const uint8_t*)w.data(), w.size(), o);
    CHECK(!bad.ok());
}

static void testBuilders() {
    ntrip::Config c; c.host = "h.example"; c.port = 2101; c.mountpoint = "M"; c.user = "u"; c.password = "p";
    const std::string r2 = ntrip::buildRequest(c, false);
    CHECK(r2.compare(0, 17, "GET /M HTTP/1.1\r\n") == 0 && has(r2, "Ntrip-Version: Ntrip/2.0") && has(r2, "Authorization: Basic dTpw\r\n") && r2.substr(r2.size() - 4) == "\r\n\r\n");
    c.v2 = false; c.user.clear();
    const std::string r1 = ntrip::buildRequest(c, false);
    CHECK(r1.compare(0, 16, "GET /M HTTP/1.0\r") == 0 && !has(r1, "Authorization") && !has(r1, "Ntrip-Version"));
    CHECK(ntrip::base64("u:p") == "dTpw" && ntrip::base64("ab") == "YWI=" && ntrip::base64("a") == "YQ==");
    const auto t = ntrip::parseSourceTable(kTable);
    CHECK(t.size() == 2 && t[0].mountpoint == "TEST1" && t[1].needsNmea && t[1].fee && !t[0].needsNmea && t[0].bitrate == 4800);
}

static void testSourceTable() {
    for (int v2 = 0; v2 < 2; v2++) {
        Caster ca;
        const bool ok = ca.start([&](SockT c, const std::string&) {
            const std::string body = kTable;
            if (v2) Caster::put(c, "HTTP/1.1 200 OK\r\nContent-Type: gnss/sourcetable\r\nContent-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body);
            else Caster::put(c, "SOURCETABLE 200 OK\r\nContent-Type: text/plain\r\n\r\n" + body);
        });
        CHECK(ok);
        if (!ok) return;
        auto cfg = cfgFor(ca); cfg.v2 = v2 != 0; cfg.mountpoint.clear();
        std::vector<ntrip::Source> t; std::string err;
        CHECK(ntrip::fetchSourceTable(cfg, t, err));
        CHECK(t.size() == 2 && !t.empty() && t[0].mountpoint == "TEST1" && t[0].country == "DEU" && std::fabs(t[0].lat - 50.10) < 1e-9);
        const std::string rq = ca.lastRequest();
        CHECK(rq.compare(0, v2 ? 16 : 16, v2 ? "GET / HTTP/1.1\r\n" : "GET / HTTP/1.0\r\n") == 0);
        CHECK(has(rq, "Authorization: Basic dTpw"));
    }
    // refused
    Caster ca;
    CHECK(ca.start([&](SockT c, const std::string&) { Caster::put(c, "HTTP/1.1 401 Unauthorized\r\nContent-Length: 0\r\n\r\n"); }));
    auto cfg = cfgFor(ca); std::vector<ntrip::Source> t; std::string err;
    CHECK(!ntrip::fetchSourceTable(cfg, t, err) && !err.empty() && !has(err, "p\r"));
}

// waits for n decoded messages
static std::vector<dect2::rtcm::Message> collect(ntrip::Client& cl, size_t n, double maxS) {
    std::vector<dect2::rtcm::Message> all;
    const auto t0 = Clock::now();
    while (all.size() < n && since(t0) < maxS) { cl.take(all); sleepMs(20); }
    return all;
}

static void testIcyStream() {
    const auto f1 = frame1005(1), f2 = frame1005(2), f3 = frame1005(3);
    std::string all = str(f1) + str(f2) + str(f3);
    Caster ca;
    CHECK(ca.start([&](SockT c, const std::string&) {
        Caster::put(c, "ICY 200 OK\r\n");
        for (size_t i = 0; i < all.size(); i += 7) { Caster::put(c, all.substr(i, 7)); sleepMs(5); }   // odd splits
        const auto t0 = Clock::now();
        while (!ca.quit && since(t0) < 1.0) sleepMs(20);
    }));
    auto cfg = cfgFor(ca); cfg.v2 = false;
    ntrip::Client cl;
    std::mutex m; std::string raw;
    cl.setRawSink([&](const uint8_t* p, size_t n) { std::lock_guard<std::mutex> lk(m); raw.append((const char*)p, n); });
    CHECK(cl.start(cfg));
    CHECK(!cl.start(cfg));   // already running
    const auto got = collect(cl, 3, 6.0);
    CHECK(got.size() == 3 && !got.empty() && got[0].type == 1005 && got[0].station.stationId == 1 && got[2].station.stationId == 3);
    CHECK(cl.bytesReceived() == all.size());
    { std::lock_guard<std::mutex> lk(m); CHECK(raw == all); }
    CHECK(cl.state() == ntrip::Client::State::Streaming);
    const std::string rq = ca.lastRequest();
    CHECK(rq.compare(0, 18, "GET /TEST1 HTTP/1.") == 0 && has(rq, "Authorization: Basic dTpw") && !has(rq, "GPGGA"));
    cl.stop();
    CHECK(cl.state() == ntrip::Client::State::Idle);
}

static void testChunkedStream() {
    const auto f1 = frame1005(11), f2 = frame1005(12);
    const std::string all = str(f1) + str(f2);
    Caster ca;
    CHECK(ca.start([&](SockT c, const std::string&) {
        Caster::put(c, "HTTP/1.1 200 OK\r\nNtrip-Version: Ntrip/2.0\r\nContent-Type: gnss/data\r\nTransfer-Encoding: chunked\r\n\r\n");
        auto chunk = [&](const std::string& d) { char h[16]; std::snprintf(h, sizeof h, "%zx\r\n", d.size()); Caster::put(c, std::string(h) + d + "\r\n"); sleepMs(10); };
        chunk(all.substr(0, 10));            // a frame cut inside a chunk
        chunk(all.substr(10, 20));
        chunk(all.substr(30));
        const auto t0 = Clock::now();
        while (!ca.quit && since(t0) < 0.5) sleepMs(20);
        Caster::put(c, "0\r\n\r\n");         // end of stream
        sleepMs(200);
    }));
    ntrip::Client cl;
    CHECK(cl.start(cfgFor(ca)));
    const auto got = collect(cl, 2, 6.0);
    CHECK(got.size() == 2 && !got.empty() && got[0].station.stationId == 11 && got.back().station.stationId == 12);
    CHECK(cl.bytesReceived() == all.size());
    const auto t0 = Clock::now();
    while (cl.state() == ntrip::Client::State::Streaming && since(t0) < 5.0) sleepMs(20);
    CHECK(cl.state() == ntrip::Client::State::Failed && has(cl.status(), "127.0.0.1"));
    CHECK(!has(cl.status(), "dTpw"));
    cl.stop();
}

static void testRefused() {
    Caster ca;
    CHECK(ca.start([&](SockT c, const std::string&) { Caster::put(c, "HTTP/1.1 401 Unauthorized\r\n\r\n"); }));
    auto cfg = cfgFor(ca); cfg.password = "secretpw";
    ntrip::Client cl;
    CHECK(cl.start(cfg));
    const auto t0 = Clock::now();
    while (cl.state() == ntrip::Client::State::Connecting && since(t0) < 5.0) sleepMs(20);
    CHECK(cl.state() == ntrip::Client::State::Failed && !cl.status().empty() && !has(cl.status(), "secretpw"));
    cl.stop();
    // no mountpoint: refused to start
    ntrip::Client c2; auto bad = cfg; bad.mountpoint.clear();
    CHECK(!c2.start(bad) && c2.state() == ntrip::Client::State::Failed);
}

static unsigned nmeaChecksum(const std::string& s) { unsigned c = 0; for (size_t i = 1; i < s.size() && s[i] != '*'; i++) c ^= (unsigned char)s[i]; return c; }

static void testGga() {
    // format
    const std::string g = ntrip::buildGga(25.25, 55.2, 12.3, 3600.0 * 13 + 60 * 5 + 7, 1, 9);
    CHECK(g.compare(0, 7, "$GPGGA,") == 0 && has(g, ",130507.00,2515.00000,N,05512.00000,E,1,09,") && has(g, ",12.3,M,"));
    CHECK(g.size() > 6 && g.substr(g.size() - 2) == "\r\n" && g[g.size() - 5] == '*');
    CHECK(std::strtoul(g.c_str() + g.size() - 4, nullptr, 16) == nmeaChecksum(g));
    const std::string s = ntrip::buildGga(-33.5, -70.25, 0, 0);
    CHECK(has(s, ",3330.00000,S,07015.00000,W,"));

    // timing: no GGA before the stream starts (the request has none), then one per interval
    std::mutex m; std::vector<std::pair<double, std::string>> lines;
    const auto t0 = Clock::now();
    Caster ca;
    CHECK(ca.start([&](SockT c, const std::string& head) {
        {
            std::lock_guard<std::mutex> lk(m);
            if (has(head, "$GPGGA")) lines.push_back({-1.0, "in request"});
        }
        sleepMs(300);                       // a slow start: nothing may arrive before ICY is sent
        Caster::put(c, "ICY 200 OK\r\n");
        std::string in; const auto ts = Clock::now();
        while (!ca.quit && since(ts) < 5.0) {
            Caster::put(c, str(frame1005(1)));
            if (Caster::readable(c, 60)) {
                char b[256]; const int k = (int)recv(c, b, sizeof b, 0);
                if (k <= 0) break;
                in.append(b, (size_t)k);
                size_t e;
                while ((e = in.find("\r\n")) != std::string::npos) { std::lock_guard<std::mutex> lk(m); lines.push_back({since(t0), in.substr(0, e + 2)}); in.erase(0, e + 2); }
            }
            { std::lock_guard<std::mutex> lk(m); if (lines.size() >= 3) break; }
        }
    }));
    auto cfg = cfgFor(ca); cfg.ggaIntervalS = 0.5;
    ntrip::Client cl;
    cl.setPosition(25.25, 55.2, 12.3);
    CHECK(cl.start(cfg));
    const auto tw = Clock::now();
    while (since(tw) < 6.0) { { std::lock_guard<std::mutex> lk(m); if (lines.size() >= 3) break; } sleepMs(20); }
    cl.stop();
    std::lock_guard<std::mutex> lk(m);
    CHECK(lines.size() >= 3);
    if (lines.size() >= 3) {
        CHECK(lines[0].first >= 0.3);                                   // not before the stream started
        CHECK(has(lines[0].second, "$GPGGA,") && has(lines[0].second, ",2515.0000") && has(lines[0].second, ",05512.0000"));
        CHECK(std::strtoul(lines[0].second.c_str() + lines[0].second.size() - 4, nullptr, 16) == nmeaChecksum(lines[0].second));
        const double d1 = lines[1].first - lines[0].first, d2 = lines[2].first - lines[1].first;
        CHECK(d1 > 0.35 && d1 < 1.5 && d2 > 0.35 && d2 < 1.5);
    }
    CHECK(cl.ggaSent() >= 3);

    // interval 0 or no position: nothing is sent
    int seen = 0;
    Caster cb;
    CHECK(cb.start([&](SockT c, const std::string&) {
        Caster::put(c, "ICY 200 OK\r\n");
        const auto ts = Clock::now();
        while (!cb.quit && since(ts) < 1.2) { Caster::put(c, str(frame1005(1))); if (Caster::readable(c, 60)) { char b[64]; const int k = (int)recv(c, b, sizeof b, 0); if (k > 0) seen += k; else break; } }
    }));
    auto cfg2 = cfgFor(cb); cfg2.ggaIntervalS = 0.2;
    ntrip::Client c2;                       // interval set but no position
    CHECK(c2.start(cfg2));
    sleepMs(1500);
    c2.stop();
    CHECK(seen == 0 && c2.ggaSent() == 0);
}

static void testStopPrompt() {
    Caster ca;
    CHECK(ca.start([&](SockT c, const std::string&) {
        Caster::put(c, "ICY 200 OK\r\n");
        const auto ts = Clock::now();
        while (!ca.quit && since(ts) < 4.0) sleepMs(20);   // silence: no data
    }));
    ntrip::Client cl;
    CHECK(cl.start(cfgFor(ca)));
    const auto tw = Clock::now();
    while (cl.state() != ntrip::Client::State::Streaming && since(tw) < 5.0) sleepMs(10);
    CHECK(cl.state() == ntrip::Client::State::Streaming);
    const auto t0 = Clock::now();
    cl.stop();
    CHECK(since(t0) < 1.5);
    CHECK(cl.state() == ntrip::Client::State::Idle);
    // restart after stop works
    CHECK(cl.start(cfgFor(ca)));
    cl.stop();
}

int main() {
    testDechunker();
    testBuilders();
    testSourceTable();
    testIcyStream();
    testChunkedStream();
    testRefused();
    testGga();
    testStopPrompt();
    if (fails) { std::printf("%d failure(s)\n", fails); return 1; }
    std::printf("gnss_ntrip ok\n");
    return 0;
}
