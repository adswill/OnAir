// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/net/felinet.h"
#include "netcompat.h"
#include "dect2/cats/cats.h"
#include "dect2/common/thread_name.h"
#include "h2_client.h"
#include "tls_conn.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <mutex>
#include <random>
#include <thread>

namespace dect2 {
namespace felinet {

std::vector<uint8_t> encodePacketIn(const std::vector<uint8_t>& raw, const std::vector<uint8_t>& uuid) {
    auto varint = [](std::vector<uint8_t>& o, size_t v) { while (v >= 128) { o.push_back((uint8_t)(v | 128)); v >>= 7; } o.push_back((uint8_t)v); };
    std::vector<uint8_t> o;
    o.push_back(0x0A); varint(o, raw.size()); o.insert(o.end(), raw.begin(), raw.end());
    o.push_back(0x12); varint(o, uuid.size()); o.insert(o.end(), uuid.begin(), uuid.end());
    return o;
}

std::vector<uint8_t> grpcMessage(const std::vector<uint8_t>& m) {
    std::vector<uint8_t> o = {0, (uint8_t)(m.size() >> 24), (uint8_t)(m.size() >> 16), (uint8_t)(m.size() >> 8), (uint8_t)m.size()};
    o.insert(o.end(), m.begin(), m.end());
    return o;
}

namespace {
struct Hop { int kind; std::string call; int ssid; };   // 0 internet, 1 past, 2 future
bool parsePath(const std::vector<uint8_t>& p, std::vector<Hop>& out) {
    for (size_t i = 0; i < p.size();) {
        if (p[i] == 0xFE) { out.push_back({0, "", 0}); i++; continue; }
        size_t j = i;
        while (j < p.size() && p[j] != 0xFD && p[j] != 0xFF) j++;
        if (j + 1 >= p.size()) return false;
        const bool fut = p[j] == 0xFD;
        Hop h{fut ? 2 : 1, std::string(p.begin() + (long)i, p.begin() + (long)j), p[j + 1]};
        i = j + 2;
        if (!fut) { if (i >= p.size()) return false; i++; }   // the RSSI byte
        out.push_back(h);
    }
    return true;
}
bool same(const Hop& h, const std::string& c, int s) { return h.call == c && h.ssid == s; }
void putHop(std::vector<uint8_t>& path, const Hop& h) {
    if (h.kind == 0) { path.push_back(0xFE); return; }
    path.insert(path.end(), h.call.begin(), h.call.end());
    path.push_back(h.kind == 1 ? 0xFF : 0xFD); path.push_back((uint8_t)h.ssid);
    if (h.kind == 1) path.push_back(0);   // no RSSI
}
}  // namespace

bool igateForm(const std::vector<uint8_t>& w, const std::string& call, int ssid, std::vector<uint8_t>& out) {
    std::vector<uint8_t> rest, path;
    int maxHops = 0;
    for (size_t i = 0; i < w.size();) {
        if (i + 2 > w.size() || i + 2 + w[i + 1] > w.size()) return false;
        const size_t len = w[i + 1];
        if (w[i] == 4 && len >= 1) { maxHops = w[i + 2]; path.assign(w.begin() + (long)i + 3, w.begin() + (long)(i + 2 + len)); }
        else rest.insert(rest.end(), w.begin() + (long)i, w.begin() + (long)(i + 2 + len));
        i += 2 + len;
    }
    std::vector<Hop> hops;
    if (!parsePath(path, hops)) return false;
    const Hop us{1, call, ssid};
    std::vector<Hop> nh;
    const auto ff = std::find_if(hops.begin(), hops.end(), [](const Hop& h) { return h.kind == 2; });
    if (ff != hops.end() && same(*ff, call, ssid)) {   // our hop was planned: it becomes a past hop, later future hops stay
        bool ins = false;
        for (const Hop& h : hops) {
            if (h.kind == 0) nh.push_back(h);
            else if (h.kind == 1) { if (same(h, call, ssid)) return false; nh.push_back(h); }
            else if (same(h, call, ssid)) { if (ins) return false; nh.push_back(us); ins = true; }
            else if (ins) nh.push_back(h);
            else return false;
        }
        if (maxHops && (int)nh.size() > maxHops) return false;
    } else {
        for (const Hop& h : hops) { if (h.kind == 2) break; nh.push_back(h); }
        nh.push_back(us);
    }
    nh.push_back({0, "", 0});
    std::vector<uint8_t> np;
    for (const Hop& h : nh) putHop(np, h);
    if (np.size() > 253) return false;
    out = rest;
    out.push_back(4); out.push_back((uint8_t)(np.size() + 1)); out.push_back((uint8_t)maxHops);
    out.insert(out.end(), np.begin(), np.end());
    if (out.size() + 2 > (size_t)cats::kMaxLen) return false;
    const uint16_t crc = cats::crc16(out.data(), out.size());
    out.push_back((uint8_t)crc); out.push_back((uint8_t)(crc >> 8));
    return true;
}

std::string makeStationId() {
    std::random_device rd;
    char b[33];
    for (int i = 0; i < 16; i++) std::snprintf(b + 2 * i, 3, "%02x", (unsigned)(rd() & 0xFF));
    return b;
}
bool parseStationId(const std::string& s, std::vector<uint8_t>& out) {
    out.clear();
    if (s.size() != 32) return false;
    for (size_t i = 0; i < 32; i += 2) {
        unsigned v;
        if (std::sscanf(s.substr(i, 2).c_str(), "%2x", &v) != 1) return false;
        out.push_back((uint8_t)v);
    }
    return true;
}

bool available() { return tls::available(); }

namespace {
struct Worker {
    std::mutex mu;
    std::condition_variable cv;
    std::deque<std::vector<uint8_t>> q;   // whiskers waiting
    Config cfg;
    Status st;
    std::thread th;
    std::atomic<bool> stop{false}, running{false};
    std::atomic<bool> on{false};
    void setErr(const std::string& e) { std::lock_guard<std::mutex> lk(mu); st.lastError = e; st.connected = false; }
    void run() {
        setThreadName("felinet");
        int backoff = 1;
        while (!stop) {
            Config c; { std::lock_guard<std::mutex> lk(mu); c = cfg; }
            std::vector<uint8_t> uuid;
            if (c.call.empty()) { setErr("set your callsign in Station settings first"); }
            else if (!parseStationId(c.stationId, uuid)) { setErr("no station id"); }
            else {
                h2::Client cl;
                std::string err;
                if (cl.open(kHost, kPort, err) && cl.beginStream(kPushPath, err)) {
                    { std::lock_guard<std::mutex> lk(mu); st.connected = true; st.lastError.clear(); }
                    backoff = 1;
                    while (!stop && cl.pump(0, err)) {
                        std::vector<uint8_t> w;
                        { std::unique_lock<std::mutex> lk(mu); cv.wait_for(lk, std::chrono::milliseconds(200), [&] { return stop || !q.empty(); }); if (stop) break; if (!q.empty()) { w = std::move(q.front()); q.pop_front(); } }
                        if (w.empty()) continue;
                        std::vector<uint8_t> raw;
                        if (!igateForm(w, c.call, c.ssid, raw)) { std::lock_guard<std::mutex> lk(mu); st.dropped++; continue; }
                        const std::vector<uint8_t> m = grpcMessage(encodePacketIn(raw, uuid));
                        if (!cl.sendData(m.data(), m.size(), err)) break;
                        std::lock_guard<std::mutex> lk(mu); st.sent++;
                    }
                }
                cl.close();
                if (!stop) setErr(err.empty() ? "disconnected" : err);
            }
            for (int i = 0; i < backoff * 10 && !stop; i++) std::this_thread::sleep_for(std::chrono::milliseconds(100));
            backoff = std::min(backoff * 2, 60);
        }
        running = false;
    }
};
Worker& W() { static Worker* w = new Worker; return *w; }
}  // namespace

void configure(const Config& c) {
    Worker& w = W();
    Config n = c;
    if (n.enabled && !available()) n.enabled = false;
    { std::lock_guard<std::mutex> lk(w.mu); w.cfg = n; if (!n.enabled) w.q.clear(); }
    w.on = n.enabled;
    if (n.enabled && !w.running.exchange(true)) {
        if (w.th.joinable()) w.th.join();
        w.stop = false;
        if (!kBrowserNoNet) w.th = std::thread([&w] { w.run(); });
    } else if (!n.enabled && w.running) {
        w.stop = true; w.cv.notify_all();
        if (w.th.joinable()) w.th.join();
        w.running = false;
        std::lock_guard<std::mutex> lk(w.mu); w.st.connected = false;
    }
}

void submit(const std::vector<uint8_t>& whiskers) {
    Worker& w = W();
    if (!w.on) return;
    { std::lock_guard<std::mutex> lk(w.mu); if (w.q.size() >= 256) w.q.pop_front(); w.q.push_back(whiskers); }
    w.cv.notify_one();
}

Status status() { Worker& w = W(); std::lock_guard<std::mutex> lk(w.mu); return w.st; }

}  // namespace felinet
}  // namespace dect2
