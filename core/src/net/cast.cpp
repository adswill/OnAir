// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Cast to a TV or speaker (DLNA / UPnP). See dect2/net/cast.h.
#include "dect2/net/cast.h"
#include "dect2/net/swarm_net.h"
#include "dect2/common/diag.h"
#include "netcompat.h"
#include <algorithm>
#include <chrono>
#include <cstring>
#include <set>
#include <thread>
#ifndef _WIN32
#include <fcntl.h>
#endif

namespace dect2::cast {
namespace {
std::string lower(std::string s) { for (auto& c : s) c = (char)tolower((unsigned char)c); return s; }
std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && isspace((unsigned char)s[a])) a++;
    while (b > a && isspace((unsigned char)s[b - 1])) b--;
    return s.substr(a, b - a);
}
// text of the first <tag>..</tag> at or after `from` inside [from,end); empty when absent
std::string tagText(const std::string& x, const std::string& tag, size_t from = 0, size_t end = std::string::npos) {
    if (end > x.size()) end = x.size();
    const std::string o = "<" + tag + ">", c = "</" + tag + ">";
    size_t a = x.find(o, from);
    if (a == std::string::npos || a >= end) return "";
    a += o.size();
    size_t b = x.find(c, a);
    if (b == std::string::npos || b > end) return "";
    return trim(x.substr(a, b - a));
}
bool parseIpv4(const std::string& h, uint32_t& ip) {
    in_addr a;
    if (h.empty() || inet_pton(AF_INET, h.c_str(), &a) != 1) return false;
    ip = ntohl(a.s_addr);
    return true;
}
void setNonBlocking(sock_t s, bool nb) {
#ifdef _WIN32
    u_long m = nb ? 1 : 0; ioctlsocket(s, FIONBIO, &m);
#else
    int f = fcntl(s, F_GETFL, 0); fcntl(s, F_SETFL, nb ? (f | O_NONBLOCK) : (f & ~O_NONBLOCK));
#endif
}
bool waitFd(sock_t s, bool write, int ms) {
    fd_set fs; FD_ZERO(&fs); FD_SET(s, &fs);
    timeval tv{ms / 1000, (ms % 1000) * 1000};
    return select((int)s + 1, write ? nullptr : &fs, write ? &fs : nullptr, nullptr, &tv) > 0;
}
int64_t nowMs() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
}   // namespace

bool parseHttpUrl(const std::string& u, Url& out) {
    if (lower(u.substr(0, 7)) != "http://") return false;
    std::string rest = u.substr(7);
    size_t slash = rest.find('/');
    std::string hp = rest.substr(0, slash);
    out.path = slash == std::string::npos ? "/" : rest.substr(slash);
    out.port = 80;
    size_t colon = hp.rfind(':');
    if (colon != std::string::npos) {
        const std::string ps = hp.substr(colon + 1);
        if (ps.empty() || ps.size() > 5 || !std::all_of(ps.begin(), ps.end(), [](char c) { return isdigit((unsigned char)c); })) return false;
        out.port = atoi(ps.c_str());
        if (out.port < 1 || out.port > 65535) return false;
        hp = hp.substr(0, colon);
    }
    out.host = hp;
    return !out.host.empty() && out.host.find_first_of(" \t\r\n@") == std::string::npos;
}

std::string buildMSearch(const std::string& st, int mx) {
    return "M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nMAN: \"ssdp:discover\"\r\nMX: " + std::to_string(std::max(1, std::min(5, mx))) +
           "\r\nST: " + st + "\r\nUSER-AGENT: OnAir/1 UPnP/1.0\r\n\r\n";
}

bool parseSsdpReply(const std::string& d, SsdpReply& out) {
    if (d.size() > 4096) return false;
    size_t eol = d.find("\r\n");
    if (eol == std::string::npos) return false;
    const std::string first = d.substr(0, eol);
    if (first.find(" 200") == std::string::npos || first.compare(0, 5, "HTTP/") != 0) return false;
    out = SsdpReply();
    size_t pos = eol + 2;
    while (pos < d.size()) {
        size_t e = d.find("\r\n", pos);
        if (e == std::string::npos) e = d.size();
        const std::string line = d.substr(pos, e - pos);
        pos = e + 2;
        size_t c = line.find(':');
        if (c == std::string::npos) continue;
        const std::string k = lower(trim(line.substr(0, c))), v = trim(line.substr(c + 1));
        if (k == "location") out.location = v; else if (k == "st") out.st = v; else if (k == "usn") out.usn = v;
    }
    return !out.location.empty();
}

bool parseDescription(const std::string& x, const std::string& loc, Device& out) {
    Url u;
    if (!parseHttpUrl(loc, u)) return false;
    Device d;
    d.location = loc; d.host = u.host; d.port = u.port;
    d.name = tagText(x, "friendlyName");
    size_t pos = 0;
    std::string conn, connT;
    bool haveAv = false;
    while (true) {
        size_t a = x.find("<service>", pos);
        if (a == std::string::npos) break;
        size_t b = x.find("</service>", a);
        if (b == std::string::npos) break;
        const std::string st = tagText(x, "serviceType", a, b);
        if (st.find(":service:ConnectionManager:") != std::string::npos) {
            std::string cu = tagText(x, "controlURL", a, b);
            if (!cu.empty() && cu[0] == '/') { conn = cu; connT = st; }
            pos = b + 10;
            continue;
        }
        if (st.find(":service:AVTransport:") != std::string::npos) {
            std::string cu = tagText(x, "controlURL", a, b);
            if (cu.empty()) return false;
            if (lower(cu.substr(0, 7)) == "http://") {
                Url cuu;   // an absolute control address must stay on the device itself
                if (!parseHttpUrl(cu, cuu) || cuu.host != u.host) return false;
                d.port = cuu.port; cu = cuu.path;
            } else if (cu[0] != '/') {
                size_t sl = u.path.rfind('/');
                cu = (sl == std::string::npos ? "/" : u.path.substr(0, sl + 1)) + cu;
            }
            d.controlPath = cu; d.serviceType = st;
            haveAv = true;
        }
        pos = b + 10;
    }
    if (!haveAv) return false;
    d.connPath = conn; d.connType = connT;
    if (d.name.empty()) d.name = d.host;
    out = d;
    return true;
}

bool locationAllowed(const std::string& loc, bool allowLoopback) {
    Url u; uint32_t ip;
    if (!parseHttpUrl(loc, u) || !parseIpv4(u.host, ip)) return false;
    if ((ip >> 24) == 127) return allowLoopback;
    return swarm::isPrivateIpv4(ip);
}

std::string xmlEscape(const std::string& s) {
    std::string o;
    for (char c : s) {
        switch (c) { case '&': o += "&amp;"; break; case '<': o += "&lt;"; break; case '>': o += "&gt;"; break; case '"': o += "&quot;"; break; case '\'': o += "&apos;"; break; default: o += c; }
    }
    return o;
}

std::string buildDidl(const std::string& uri, const std::string& title, const std::string& mime) {
    return "<DIDL-Lite xmlns=\"urn:schemas-upnp-org:metadata-1-0/DIDL-Lite/\" xmlns:dc=\"http://purl.org/dc/elements/1.1/\" "
           "xmlns:upnp=\"urn:schemas-upnp-org:metadata-1-0/upnp/\"><item id=\"0\" parentID=\"-1\" restricted=\"1\"><dc:title>" + xmlEscape(title) +
           "</dc:title><upnp:class>" + (mime.compare(0, 6, "audio/") == 0 ? "object.item.audioItem.audioBroadcast" : "object.item.videoItem.videoBroadcast") + "</upnp:class><res protocolInfo=\"http-get:*:" + xmlEscape(mime) + ":*\">" + xmlEscape(uri) +
           "</res></item></DIDL-Lite>";
}

std::string buildSoapBody(const std::string& st, const std::string& action, const std::string& args) {
    return "<?xml version=\"1.0\" encoding=\"utf-8\"?><s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
           "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body><u:" + action + " xmlns:u=\"" + st + "\">" + args + "</u:" + action + "></s:Body></s:Envelope>";
}
std::string buildSetUriBody(const Device& d, const std::string& uri, const std::string& title, const std::string& mime) {
    return buildSoapBody(d.serviceType, "SetAVTransportURI", "<InstanceID>0</InstanceID><CurrentURI>" + xmlEscape(uri) + "</CurrentURI><CurrentURIMetaData>" +
                                                                 xmlEscape(buildDidl(uri, title, mime)) + "</CurrentURIMetaData>");
}
std::string buildPlayBody(const Device& d) { return buildSoapBody(d.serviceType, "Play", "<InstanceID>0</InstanceID><Speed>1</Speed>"); }
std::string buildStopBody(const Device& d) { return buildSoapBody(d.serviceType, "Stop", "<InstanceID>0</InstanceID>"); }

std::string buildProtocolInfoBody(const Device& d) { return buildSoapBody(d.connType, "GetProtocolInfo", ""); }
std::string buildConnRequest(const Device& d, const std::string& action, const std::string& body) {
    return "POST " + d.connPath + " HTTP/1.1\r\nHOST: " + d.host + ":" + std::to_string(d.port) + "\r\nContent-Type: text/xml; charset=\"utf-8\"\r\nSOAPACTION: \"" +
           d.connType + "#" + action + "\"\r\nContent-Length: " + std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
}

static std::string xmlUnescape(std::string s) {
    static const char* const ent[][2] = {{"&lt;", "<"}, {"&gt;", ">"}, {"&quot;", "\""}, {"&apos;", "'"}, {"&amp;", "&"}};
    for (auto& e : ent) for (size_t p = 0; (p = s.find(e[0], p)) != std::string::npos; p += strlen(e[1])) s.replace(p, strlen(e[0]), e[1]);
    return s;
}
std::vector<std::string> parseSinkList(const std::string& x) {
    std::vector<std::string> out;
    const std::string list = xmlUnescape(tagText(x, "Sink"));
    size_t a = 0;
    while (a <= list.size() && out.size() < 512) {
        size_t b = list.find(',', a);
        if (b == std::string::npos) b = list.size();
        const std::string e = trim(list.substr(a, b - a));
        if (!e.empty()) out.push_back(e);
        a = b + 1;
    }
    return out;
}
Format chooseFormat(const std::vector<std::string>& sinks, bool wantVideo) {
    if (sinks.empty()) return wantVideo ? Format::Ts : Format::Audio;
    bool ts = false, hls = false, audio = false;
    for (const auto& e : sinks) {
        const std::string l = lower(e);
        if (l.rfind("http-get:", 0) != 0) continue;
        if (l.find("video/mpeg") != std::string::npos || l.find("video/mp2t") != std::string::npos || l.find("video/vnd.dlna.mpeg-tts") != std::string::npos) ts = true;
        else if (l.find("mpegurl") != std::string::npos) hls = true;
        else if (l.find(":audio/") != std::string::npos) audio = true;
    }
    if (wantVideo && ts) return Format::Ts;
    if (hls) return Format::Hls;
    if (ts) return Format::Ts;
    return audio ? Format::Audio : Format::None;
}
const char* mimeFor(Format f) {
    switch (f) { case Format::Hls: return "application/vnd.apple.mpegurl"; case Format::Audio: return "audio/mpeg"; default: return "video/mpeg"; }
}

std::string buildSoapRequest(const Device& d, const std::string& action, const std::string& body) {
    return "POST " + d.controlPath + " HTTP/1.1\r\nHOST: " + d.host + ":" + std::to_string(d.port) + "\r\nContent-Type: text/xml; charset=\"utf-8\"\r\nSOAPACTION: \"" +
           d.serviceType + "#" + action + "\"\r\nContent-Length: " + std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
}

int httpExchange(const std::string& host, int port, const std::string& request, int timeoutMs, std::string& response, std::string& err) {
    netInit();
    response.clear();
    sockaddr_in to{}; to.sin_family = AF_INET; to.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, host.c_str(), &to.sin_addr) != 1) { err = "not an IPv4 address"; return 0; }
    sock_t s = socket(AF_INET, SOCK_STREAM, 0);
    if (s == kBadSock) { err = "cannot open a socket"; return 0; }
    const int64_t end = nowMs() + timeoutMs;
    setNonBlocking(s, true);
    int rc = connect(s, (sockaddr*)&to, sizeof to);
    if (rc != 0 && !waitFd(s, true, timeoutMs)) { sockClose(s); err = "the device did not answer"; return 0; }
    int soerr = 0; socklen_t sl = sizeof soerr;
    getsockopt(s, SOL_SOCKET, SO_ERROR, (char*)&soerr, &sl);
    if (soerr != 0) { sockClose(s); err = "the device refused the connection"; return 0; }
    setNonBlocking(s, false);
    size_t sent = 0;
    while (sent < request.size()) {
        long long n = sockSend(s, request.data() + sent, request.size() - sent);
        if (n <= 0) { sockClose(s); err = "sending failed"; return 0; }
        sent += (size_t)n;
    }
    std::string raw;
    char buf[4096];
    while (raw.size() < (2u << 20)) {
        const int64_t left = end - nowMs();
        if (left <= 0 || !waitFd(s, false, (int)left)) break;
        long long n = sockRecv(s, buf, sizeof buf);
        if (n <= 0) break;
        raw.append(buf, (size_t)n);
    }
    sockClose(s);
    if (raw.compare(0, 5, "HTTP/") != 0 || raw.size() < 12) { err = "no answer from the device"; return 0; }
    const int code = atoi(raw.c_str() + 9);
    size_t hb = raw.find("\r\n\r\n");
    response = hb == std::string::npos ? "" : raw.substr(hb + 4);
    return code;
}

struct Caster::Impl {
    mutable std::mutex mu;
    std::vector<Device> found;
    std::atomic<bool> busy{false};
    std::thread th;
    void join() { if (th.joinable()) th.join(); }
    void search() {
        std::vector<Device> out;
        std::set<std::string> seen;
        netInit();
        const auto ifs = swarm::privateInterfaces();
        sock_t s = socket(AF_INET, SOCK_DGRAM, 0);
        if (s != kBadSock && !ifs.empty()) {
            const std::string q = buildMSearch();
            for (auto& f : ifs) {
                in_addr ia; ia.s_addr = htonl(f.ip);
                if (setsockopt(s, IPPROTO_IP, IP_MULTICAST_IF, (const char*)&ia, sizeof ia) != 0) continue;
                unsigned char ttl = 2; setsockopt(s, IPPROTO_IP, IP_MULTICAST_TTL, (const char*)&ttl, sizeof ttl);
                sockaddr_in to{}; to.sin_family = AF_INET; to.sin_port = htons(1900); inet_pton(AF_INET, "239.255.255.250", &to.sin_addr);
                sockSendTo(s, q.data(), q.size(), to);
            }
            const int64_t end = nowMs() + 3000;
            while (nowMs() < end && seen.size() < 32) {
                if (!waitFd(s, false, (int)std::max<int64_t>(1, end - nowMs()))) break;
                char b[4096]; sockaddr_in from{}; socklen_t fl = sizeof from;
#ifdef _WIN32
                int n = recvfrom(s, b, (int)sizeof b, 0, (sockaddr*)&from, &fl);
#else
                ssize_t n = recvfrom(s, b, sizeof b, 0, (sockaddr*)&from, &fl);
#endif
                if (n <= 0) continue;
                SsdpReply r;
                if (!parseSsdpReply(std::string(b, (size_t)n), r) || !locationAllowed(r.location) || !seen.insert(r.location).second) continue;
                Url u; parseHttpUrl(r.location, u);
                std::string xml, err;
                if (httpExchange(u.host, u.port, "GET " + u.path + " HTTP/1.1\r\nHOST: " + u.host + ":" + std::to_string(u.port) + "\r\nConnection: close\r\n\r\n", 2500, xml, err) != 200) continue;
                Device d;
                if (parseDescription(xml, r.location, d)) out.push_back(d);
            }
        }
        if (s != kBadSock) sockClose(s);
        std::lock_guard<std::mutex> g(mu);
        found = out;
        busy = false;
    }
};

Caster::Caster() : p_(new Impl) {}
Caster::~Caster() { p_->join(); }
void Caster::discover() {
    if (p_->busy.exchange(true)) return;
    p_->join();
    if (!kBrowserNoNet) p_->th = std::thread([this] { p_->search(); });
}
bool Caster::searching() const { return p_->busy; }
std::vector<Device> Caster::devices() const { std::lock_guard<std::mutex> g(p_->mu); return p_->found; }

static bool soap(const Device& d, const std::string& action, const std::string& body, std::string& err) {
    std::string resp;
    const int code = httpExchange(d.host, d.port, buildSoapRequest(d, action, body), 6000, resp, err);
    if (code == 200) return true;
    if (code != 0) {
        DIAG(514729, "The device %s refused the %s command (HTTP %d), so casting did not start.", d.name.c_str(), action.c_str(), code);
        err = d.name + " refused the " + action + " command";
    } else DIAG(514731, "The device %s could not be reached for the %s command (%s).", d.name.c_str(), action.c_str(), err.c_str());
    return false;
}
bool Caster::play(const Device& d, const std::string& url, const std::string& title, std::string& err) {
    if (!soap(d, "SetAVTransportURI", buildSetUriBody(d, url, title), err)) return false;
    return soap(d, "Play", buildPlayBody(d), err);
}
bool Caster::stop(const Device& d, std::string& err) { return soap(d, "Stop", buildStopBody(d), err); }

bool Caster::sinks(const Device& d, std::vector<std::string>& out, std::string& err) {
    out.clear();
    if (d.connPath.empty() || d.connType.empty()) return true;
    std::string resp;
    const int code = httpExchange(d.host, d.port, buildConnRequest(d, "GetProtocolInfo", buildProtocolInfoBody(d)), 5000, resp, err);
    if (code != 200) { err = d.name + " did not say which formats it plays"; return false; }
    out = parseSinkList(resp);
    return true;
}
bool Caster::playBest(const Device& d, const std::string& tsUrl, const std::string& hlsUrl, const std::string& title, Format& used, std::string& err) {
    std::vector<std::string> sk; std::string e2;
    sinks(d, sk, e2);   // a device that does not answer is tried with the transport stream, as before
    used = chooseFormat(sk);
    if (used == Format::None || used == Format::Audio) {
        err = d.name + " only plays audio files or formats OnAir SDR cannot send";
        DIAG(514733, "The device %s lists no video format OnAir SDR can send (transport stream or HLS), so casting did not start.", d.name.c_str());
        return false;
    }
    const std::string& url = used == Format::Hls ? hlsUrl : tsUrl;
    if (!soap(d, "SetAVTransportURI", buildSetUriBody(d, url, title, mimeFor(used)), err)) return false;
    return soap(d, "Play", buildPlayBody(d), err);
}

}   // namespace dect2::cast
