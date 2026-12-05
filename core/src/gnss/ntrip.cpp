// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// NTRIP client, see dect2/gnss/ntrip.h. Message texts never contain the password.
#include "dect2/gnss/ntrip.h"
#include "dect2/common/diag.h"
#include "../net/tcp_client.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>

namespace dect2::ntrip {

namespace {
using Clock = std::chrono::steady_clock;
double secsSince(Clock::time_point t) { return std::chrono::duration<double>(Clock::now() - t).count(); }

std::string lower(std::string s) { for (char& c : s) c = (char)std::tolower((unsigned char)c); return s; }
std::vector<std::string> splitSemi(const std::string& l) {
    std::vector<std::string> o; size_t a = 0;
    while (true) { const size_t b = l.find(';', a); if (b == std::string::npos) { o.push_back(l.substr(a)); break; } o.push_back(l.substr(a, b - a)); a = b + 1; }
    return o;
}
bool timedOut() {
#ifdef _WIN32
    const int e = WSAGetLastError(); return e == WSAETIMEDOUT || e == WSAEWOULDBLOCK;
#else
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
#endif
}
// >0 bytes, 0 closed by the peer, -1 nothing within the receive timeout, -2 error
long long recvSome(sock_t s, uint8_t* b, size_t n) {
    const long long k = sockRecv(s, b, n);
    if (k > 0) return k;
    if (k == 0) return 0;
    return timedOut() ? -1 : -2;
}
std::string trimEnds(std::string s) { while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' ')) s.pop_back(); return s; }


// every user-facing text lives here once (a diagnostic code and its sentence are unique in the tree); none of them can hold the password
std::string eEmptyHost() { return DIAG_TEXT(712397, "The NTRIP caster address was left empty, so nothing was connected."); }
std::string eEmptyMount() { return DIAG_TEXT(878997, "The NTRIP caster address or mountpoint was left empty, so no correction stream was started."); }
std::string eListFail(const std::string& host, const std::string& why) { return DIAG_TEXT(404728, "The list of mountpoints could not be read from the NTRIP caster %s (%s).", host.c_str(), why.c_str()); }
std::string eUnreachable(const std::string& host, const std::string& why) { return DIAG_TEXT(189849, "The NTRIP caster %s could not be reached (%s), so no correction stream is running.", host.c_str(), why.c_str()); }
std::string eClosedEarly(const std::string& host) { return DIAG_TEXT(478933, "The NTRIP caster %s closed the connection before it answered, so no correction stream is running.", host.c_str()); }
std::string eNotNtrip(const std::string& host) { return DIAG_TEXT(423702, "The NTRIP caster %s did not answer like an NTRIP server (the port may need TLS, which OnAir SDR does not support).", host.c_str()); }
std::string eRefused(const std::string& host) { return DIAG_TEXT(351527, "The NTRIP caster %s refused the user name or password.", host.c_str()); }
std::string eListStatus(const std::string& host, const std::string& st) { return DIAG_TEXT(352066, "The NTRIP caster %s answered \"%s\" instead of its list of mountpoints.", host.c_str(), st.c_str()); }
std::string eListEmpty(const std::string& host) { return DIAG_TEXT(256353, "The NTRIP caster %s sent no usable list of mountpoints.", host.c_str()); }
std::string eNoMount(const std::string& host, const std::string& mp) { return DIAG_TEXT(882197, "The NTRIP caster %s does not know the mountpoint %s and sent its list of mountpoints instead.", host.c_str(), mp.c_str()); }
std::string eStatus(const std::string& host, const std::string& st) { return DIAG_TEXT(520305, "The NTRIP caster %s answered \"%s\" instead of starting the stream.", host.c_str(), st.c_str()); }
std::string eDamaged(const std::string& host) { return DIAG_TEXT(495899, "The NTRIP caster %s sent a damaged stream, so the correction stream stopped.", host.c_str()); }
std::string eEnded(const std::string& host) { return DIAG_TEXT(711054, "The NTRIP caster %s ended the stream, so the correction stream stopped.", host.c_str()); }
std::string eSilent(const std::string& host) { return DIAG_TEXT(422289, "The NTRIP caster %s sent no data for a long time, so the correction stream stopped.", host.c_str()); }
std::string eSlow(const std::string& host) { return DIAG_TEXT(143845, "The NTRIP caster %s did not answer the request in time, so no correction stream is running.", host.c_str()); }

struct Head {
    bool ok = false;           // 200 (HTTP, ICY)
    bool chunked = false;
    bool icy = false;
    bool sourceTable = false;  // "SOURCETABLE 200 OK" (v1) or a 200 answer to a source table request
    bool notNtrip = false;
    bool refused = false;      // 401, 403 or "ERROR - Bad Password"
    std::string statusLine;
    size_t consumed = 0;       // bytes of the buffer that were header
};
// 0 = need more bytes, 1 = parsed
int parseHead(const std::string& b, Head& h) {
    h = Head{};
    if (b.compare(0, 10, "ICY 200 OK") == 0) {
        const size_t e = b.find("\r\n");
        if (e == std::string::npos) return 0;
        h.ok = h.icy = true; h.statusLine = b.substr(0, e); h.consumed = e + 2;
        return 1;
    }
    if (b.compare(0, 11, "SOURCETABLE") == 0) {
        const size_t e = b.find("\r\n\r\n");
        if (e == std::string::npos) { if (b.size() > 16384) { h.notNtrip = true; return 1; } return 0; }
        h.sourceTable = true; h.ok = true; h.statusLine = b.substr(0, b.find("\r\n")); h.consumed = e + 4;
        return 1;
    }
    if (b.compare(0, 5, "ERROR") == 0) {
        const size_t e = b.find("\r\n");
        if (e == std::string::npos) return 0;
        h.refused = lower(b).find("password") != std::string::npos || lower(b).find("unauthor") != std::string::npos;
        h.statusLine = b.substr(0, e); h.consumed = e + 2;
        return 1;
    }
    if (b.compare(0, 5, "HTTP/") == 0) {
        const size_t e = b.find("\r\n\r\n");
        if (e == std::string::npos) { if (b.size() > 16384) { h.notNtrip = true; return 1; } return 0; }
        h.consumed = e + 4;
        const size_t le = b.find("\r\n");
        h.statusLine = b.substr(0, le);
        const int code = h.statusLine.size() > 9 ? atoi(h.statusLine.c_str() + 9) : 0;
        h.ok = code == 200;
        h.refused = code == 401 || code == 403;
        const std::string hd = lower(b.substr(0, e));
        h.chunked = hd.find("transfer-encoding: chunked") != std::string::npos;
        h.sourceTable = hd.find("gnss/sourcetable") != std::string::npos;
        return 1;
    }
    if (b.size() >= 12) { h.notNtrip = true; return 1; }
    return 0;
}
} // namespace

// ---------------------------------------------------------------------------------------------------------------------------------- helpers
std::string base64(const std::string& s) {
    static const char* t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string o;
    size_t i = 0;
    for (; i + 2 < s.size(); i += 3) {
        const uint32_t v = ((uint8_t)s[i] << 16) | ((uint8_t)s[i + 1] << 8) | (uint8_t)s[i + 2];
        o += t[v >> 18]; o += t[(v >> 12) & 63]; o += t[(v >> 6) & 63]; o += t[v & 63];
    }
    if (i + 1 == s.size()) { const uint32_t v = (uint8_t)s[i] << 16; o += t[v >> 18]; o += t[(v >> 12) & 63]; o += "=="; }
    else if (i + 2 == s.size()) { const uint32_t v = ((uint8_t)s[i] << 16) | ((uint8_t)s[i + 1] << 8); o += t[v >> 18]; o += t[(v >> 12) & 63]; o += t[(v >> 6) & 63]; o += '='; }
    return o;
}

std::string buildGga(double lat, double lon, double alt, double utc, int fix, int sats) {
    const double sod = std::fmod(std::fmod(utc, 86400.0) + 86400.0, 86400.0);
    long cs = std::lround(sod * 100.0);
    if (cs >= 8640000) cs -= 8640000;
    const int hh = (int)(cs / 360000), mm = (int)(cs / 6000 % 60), ss = (int)(cs / 100 % 60), ff = (int)(cs % 100);
    auto coord = [](double v, int& deg, long& min5) {   // minutes in units of 1e-5
        v = std::fabs(v);
        long total = std::lround(v * 60.0 * 1e5);
        deg = (int)(total / 6000000); min5 = total % 6000000;
    };
    int ld, od; long lm, om;
    coord(lat, ld, lm); coord(lon, od, om);
    char body[200];
    snprintf(body, sizeof body, "GPGGA,%02d%02d%02d.%02d,%02d%02ld.%05ld,%c,%03d%02ld.%05ld,%c,%d,%02d,1.0,%.1f,M,0.0,M,,",
             hh, mm, ss, ff, ld, lm / 100000, lm % 100000, lat < 0 ? 'S' : 'N', od, om / 100000, om % 100000, lon < 0 ? 'W' : 'E', fix, sats, alt);
    unsigned cks = 0;
    for (const char* p = body; *p; p++) cks ^= (unsigned char)*p;
    char out[260];
    snprintf(out, sizeof out, "$%s*%02X\r\n", body, cks);
    return out;
}

std::string buildRequest(const Config& c, bool sourceTable) {
    const std::string path = sourceTable ? "/" : "/" + c.mountpoint;
    std::string r = "GET " + path + (c.v2 ? " HTTP/1.1\r\n" : " HTTP/1.0\r\n");
    if (c.v2) r += "Host: " + c.host + ":" + std::to_string(c.port) + "\r\nNtrip-Version: Ntrip/2.0\r\n";
    r += "User-Agent: NTRIP OnAir/4.8\r\n";
    if (!c.user.empty()) r += "Authorization: Basic " + base64(c.user + ":" + c.password) + "\r\n";
    if (c.v2) r += "Connection: close\r\n";
    return r + "\r\n";
}

std::vector<Source> parseSourceTable(const std::string& text) {
    std::vector<Source> out;
    size_t a = 0;
    while (a < text.size()) {
        size_t b = text.find('\n', a);
        if (b == std::string::npos) b = text.size();
        const std::string line = trimEnds(text.substr(a, b - a));
        a = b + 1;
        if (line.compare(0, 4, "STR;") != 0) continue;
        const auto f = splitSemi(line);
        if (f.size() < 12 || f[1].empty()) continue;
        auto at = [&](size_t i) { return i < f.size() ? f[i] : std::string(); };
        Source s;
        s.mountpoint = f[1]; s.identifier = at(2); s.format = at(3); s.formatDetails = at(4);
        s.carrier = atoi(at(5).c_str()); s.navSystem = at(6); s.network = at(7); s.country = at(8);
        s.lat = atof(at(9).c_str()); s.lon = atof(at(10).c_str());
        s.needsNmea = at(11) == "1"; s.authentication = at(15); s.fee = at(16) == "Y"; s.bitrate = atoi(at(17).c_str());
        s.misc = at(18);
        out.push_back(std::move(s));
    }
    return out;
}

void Dechunker::feed(const uint8_t* d, size_t n, std::string& out) {
    for (size_t i = 0; i < n && ok_ && !done_;) {
        switch (st_) {
            case Size: {
                const char c = (char)d[i++];
                if (c == '\n') {
                    std::string l = trimEnds(line_);
                    const size_t sc = l.find(';');
                    if (sc != std::string::npos) l.resize(sc);
                    line_.clear();
                    if (l.empty() || l.size() > 8 || l.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos) { ok_ = false; break; }
                    left_ = (size_t)strtoul(l.c_str(), nullptr, 16);
                    st_ = left_ == 0 ? Trailer : Data;
                } else if (line_.size() < 64) line_ += c;
                else ok_ = false;
                break;
            }
            case Data: {
                const size_t k = std::min(left_, n - i);
                out.append((const char*)d + i, k);
                i += k; left_ -= k;
                if (left_ == 0) st_ = DataEnd;
                break;
            }
            case DataEnd: {
                const char c = (char)d[i++];
                if (c == '\n') st_ = Size;
                else if (c != '\r') ok_ = false;
                break;
            }
            case Trailer: {          // after the last chunk: optional trailer lines until an empty line
                const char c = (char)d[i++];
                if (c == '\n') { if (trimEnds(line_).empty()) done_ = true; line_.clear(); }
                else if (line_.size() < 256) line_ += c;
                break;
            }
        }
    }
}

// ---------------------------------------------------------------------------------------------------------------------------------- source table
bool fetchSourceTable(const Config& c, std::vector<Source>& out, std::string& err) {
    out.clear(); err.clear();
    if (c.host.empty()) { err = eEmptyHost(); return false; }
    std::string why;
    sock_t s = tcpConnect(c.host, c.port, c.connectTimeoutMs, why);
    if (s == kBadSock) { err = eListFail(c.host, why); return false; }
    sockRecvTimeout(s, 1000);
    const std::string req = buildRequest(c, true);
    if (!sockSendAll(s, req.data(), req.size())) { sockClose(s); err = eListFail(c.host, "sending the request failed"); return false; }
    std::string buf, body;
    Head h; bool haveHead = false;
    Dechunker dc;
    const auto t0 = Clock::now();
    uint8_t tmp[4096];
    bool ended = false;
    while (!ended && secsSince(t0) < 20.0 && body.size() < (2u << 20)) {
        const long long k = recvSome(s, tmp, sizeof tmp);
        if (k == 0) break;
        if (k == -2) break;
        if (k < 0) continue;
        if (!haveHead) {
            buf.append((const char*)tmp, (size_t)k);
            if (!parseHead(buf, h)) continue;
            haveHead = true;
            if (h.notNtrip || h.refused || (!h.ok && !h.sourceTable)) break;
            const std::string rest = buf.substr(h.consumed);
            if (h.chunked) dc.feed((const uint8_t*)rest.data(), rest.size(), body); else body = rest;
        } else if (h.chunked) dc.feed(tmp, (size_t)k, body);
        else body.append((const char*)tmp, (size_t)k);
        if (body.find("ENDSOURCETABLE") != std::string::npos || (h.chunked && (dc.done() || !dc.ok()))) ended = true;
    }
    sockClose(s);
    if (!haveHead || h.notNtrip) { err = eNotNtrip(c.host); return false; }
    if (h.refused) { err = eRefused(c.host); return false; }
    if (!h.ok) { err = eListStatus(c.host, h.statusLine); return false; }
    out = parseSourceTable(body);
    if (out.empty()) { err = eListEmpty(c.host); return false; }
    return true;
}

// ---------------------------------------------------------------------------------------------------------------------------------- client
bool Client::start(const Config& c) {
    if (th_.joinable()) {
        if (state_.load() == State::Connecting || state_.load() == State::Streaming) return false;
        th_.join();
    }
    if (c.host.empty() || c.mountpoint.empty()) {
        setStatus(State::Failed, eEmptyMount());
        return false;
    }
    stop_ = false;
    { std::lock_guard<std::mutex> lk(mu_); dec_.reset(); }
    setStatus(State::Connecting, "Connecting to " + c.host + ":" + std::to_string(c.port) + " ...");
    th_ = std::thread([this, c] { run(c); });
    return true;
}

void Client::stop() {
    stop_ = true;
    const long long s = sock_.load();
    if (s >= 0) sockShutdown((sock_t)s);
    if (th_.joinable()) th_.join();
    if (state_.load() != State::Failed) setStatus(State::Idle, "Stopped");
}

void Client::setPosition(double lat, double lon, double alt) { std::lock_guard<std::mutex> lk(mu_); lat_ = lat; lon_ = lon; alt_ = alt; havePos_ = true; }
void Client::clearPosition() { std::lock_guard<std::mutex> lk(mu_); havePos_ = false; }
std::string Client::status() const { std::lock_guard<std::mutex> lk(mu_); return status_; }
void Client::setStatus(State s, const std::string& t) { { std::lock_guard<std::mutex> lk(mu_); status_ = t; } state_ = s; }
void Client::take(std::vector<rtcm::Message>& out) { std::lock_guard<std::mutex> lk(mu_); for (auto& m : pending_) out.push_back(std::move(m)); pending_.clear(); }
void Client::setRawSink(std::function<void(const uint8_t*, size_t)> f) { std::lock_guard<std::mutex> lk(mu_); sink_ = std::move(f); }
rtcm::Stats Client::decoderStats() const { std::lock_guard<std::mutex> lk(mu_); return dec_.stats(); }

void Client::run(Config c) {
    std::string why;
    sock_t s = tcpConnect(c.host, c.port, c.connectTimeoutMs, why);
    if (s == kBadSock) { setStatus(State::Failed, eUnreachable(c.host, why)); return; }
    sock_ = (long long)s;
    sockRecvTimeout(s, 500);
    auto done = [&](State st, const std::string& t) { sock_ = -1; sockClose(s); if (!stop_) setStatus(st, t); };
    const std::string req = buildRequest(c, false);
    if (!sockSendAll(s, req.data(), req.size())) { done(State::Failed, eClosedEarly(c.host)); return; }

    std::string buf;
    Head h;
    uint8_t tmp[4096];
    const auto t0 = Clock::now();
    while (!stop_ && !parseHead(buf, h)) {
        const long long k = recvSome(s, tmp, sizeof tmp);
        if (k > 0) buf.append((const char*)tmp, (size_t)k);
        else if (k == 0 || k == -2) { done(State::Failed, eClosedEarly(c.host)); return; }
        else if (secsSince(t0) * 1000.0 > c.connectTimeoutMs) { done(State::Failed, eSlow(c.host)); return; }
    }
    if (stop_) { done(State::Idle, "Stopped"); return; }
    if (h.notNtrip) { done(State::Failed, eNotNtrip(c.host)); return; }
    if (h.refused) { done(State::Failed, eRefused(c.host)); return; }
    if (h.sourceTable && !h.icy) { done(State::Failed, eNoMount(c.host, c.mountpoint)); return; }
    if (!h.ok) { done(State::Failed, eStatus(c.host, h.statusLine)); return; }

    setStatus(State::Streaming, "Receiving " + c.mountpoint + " from " + c.host);
    Dechunker dc;
    bool skipCrlf = h.icy;
    auto lastData = Clock::now();
    auto lastGga = Clock::now() - std::chrono::hours(1);
    std::string rest = buf.substr(h.consumed);
    std::string data;
    bool first = true;
    while (!stop_) {
        long long k = 0;
        if (first && !rest.empty() && rest.size() <= sizeof tmp) { k = (long long)rest.size(); std::copy(rest.begin(), rest.end(), tmp); }
        else k = recvSome(s, tmp, sizeof tmp);
        first = false;
        if (k > 0) {
            lastData = Clock::now();
            const uint8_t* p = tmp; size_t n = (size_t)k;
            if (h.chunked) { data.clear(); dc.feed(p, n, data); if (!dc.ok()) { done(State::Failed, eDamaged(c.host)); return; } p = (const uint8_t*)data.data(); n = data.size(); }
            if (skipCrlf) { while (n && (*p == '\r' || *p == '\n')) { p++; n--; } if (n) skipCrlf = false; }
            if (n) {
                bytes_ += n;
                std::function<void(const uint8_t*, size_t)> sk;
                { std::lock_guard<std::mutex> lk(mu_); dec_.feed(p, n, pending_); if (pending_.size() > 4096) pending_.erase(pending_.begin(), pending_.begin() + (std::ptrdiff_t)(pending_.size() - 4096)); sk = sink_; }
                if (sk) sk(p, n);
            }
            if (h.chunked && dc.done()) { done(State::Failed, eEnded(c.host)); return; }
        } else if (k == 0 || k == -2) {
            done(State::Failed, eEnded(c.host)); return;
        } else if (secsSince(lastData) > c.silenceTimeoutS) {
            done(State::Failed, eSilent(c.host)); return;
        }
        if (c.ggaIntervalS > 0 && secsSince(lastGga) >= c.ggaIntervalS) {
            double la, lo, al; bool have;
            { std::lock_guard<std::mutex> lk(mu_); have = havePos_; la = lat_; lo = lon_; al = alt_; }
            if (have) {
                const std::string g = buildGga(la, lo, al, (double)std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count());
                if (sockSendAll(s, g.data(), g.size())) gga_++;
                lastGga = Clock::now();
            }
        }
    }
    sock_ = -1; sockClose(s);
}

} // namespace dect2::ntrip
