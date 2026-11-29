// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Cast to a TV or speaker: SSDP reply parsing (also hostile), device description parsing, SOAP message building, address rules, and a loopback
// fake renderer that receives SetAVTransportURI + Play and then fetches the stream from a fake OnAir server.
#include "dect2/net/cast.h"
#include "dect2/net/chromecast.h"
#include "../../core/src/net/netcompat.h"
#include <atomic>
#include <cstring>
#include <thread>
using namespace dect2::cast;
using dect2::sock_t;
#include "../common/test_util.h"

static const char* kDesc =
    "<?xml version=\"1.0\"?><root><device><friendlyName>Living room TV</friendlyName><serviceList>"
    "<service><serviceType>urn:schemas-upnp-org:service:RenderingControl:1</serviceType><controlURL>/rc</controlURL></service>"
    "<service><serviceType>urn:schemas-upnp-org:service:AVTransport:1</serviceType><controlURL>/ctl</controlURL></service>"
    "</serviceList></device></root>";

static void testParsing() {
    SsdpReply r;
    CHECK(parseSsdpReply("HTTP/1.1 200 OK\r\nCACHE-CONTROL: max-age=1800\r\nLOCATION: http://192.168.1.20:49152/desc.xml\r\nST: urn:schemas-upnp-org:device:MediaRenderer:1\r\nUSN: uuid:abc\r\n\r\n", r), "good reply");
    CHECK(r.location == "http://192.168.1.20:49152/desc.xml" && r.usn == "uuid:abc", "fields %s", r.location.c_str());
    CHECK(!parseSsdpReply("NOTIFY * HTTP/1.1\r\nLOCATION: http://x/\r\n\r\n", r), "not a reply");
    CHECK(!parseSsdpReply("HTTP/1.1 200 OK\r\nST: x\r\n\r\n", r), "no location");
    CHECK(!parseSsdpReply(std::string(5000, 'a'), r), "oversize");
    CHECK(!parseSsdpReply("", r), "empty");
    const std::string q = buildMSearch();
    CHECK(q.find("M-SEARCH * HTTP/1.1\r\n") == 0 && q.find("MAN: \"ssdp:discover\"") != std::string::npos && q.find("239.255.255.250:1900") != std::string::npos, "msearch");

    Device d;
    CHECK(parseDescription(kDesc, "http://192.168.1.20:49152/desc.xml", d), "description");
    CHECK(d.name == "Living room TV" && d.host == "192.168.1.20" && d.port == 49152 && d.controlPath == "/ctl" && d.serviceType == "urn:schemas-upnp-org:service:AVTransport:1", "device %s %s", d.name.c_str(), d.controlPath.c_str());
    CHECK(!parseDescription("<root><device><friendlyName>x</friendlyName></device></root>", "http://192.168.1.20/d.xml", d), "no AVTransport");
    CHECK(!parseDescription("<service><serviceType>urn:x:service:AVTransport:1</serviceType><controlURL>http://8.8.8.8/c</controlURL></service>", "http://192.168.1.20/d.xml", d), "control on another host");
    CHECK(!parseDescription(kDesc, "https://192.168.1.20/d.xml", d), "https location");
    CHECK(parseDescription("<service><serviceType>urn:x:service:AVTransport:1</serviceType><controlURL>ctl</controlURL></service>", "http://10.0.0.5/a/d.xml", d) && d.controlPath == "/a/ctl", "relative control %s", d.controlPath.c_str());

    CHECK(locationAllowed("http://192.168.1.20:80/d.xml") && locationAllowed("http://10.1.2.3/d") && locationAllowed("http://172.16.0.9/d"), "private ok");
    CHECK(!locationAllowed("http://8.8.8.8/d") && !locationAllowed("http://example.com/d") && !locationAllowed("http://127.0.0.1/d") && locationAllowed("http://127.0.0.1/d", true), "public refused");
    CHECK(!locationAllowed("http://192.168.1.20@8.8.8.8/d"), "userinfo trick");
    Url u;
    CHECK(parseHttpUrl("http://h:8080/p?q=1", u) && u.host == "h" && u.port == 8080 && u.path == "/p?q=1", "url");
    CHECK(!parseHttpUrl("http://h:99999/", u) && !parseHttpUrl("ftp://h/", u) && !parseHttpUrl("http://h:ab/", u), "bad urls");
}

static void testSoap() {
    Device d; parseDescription(kDesc, "http://192.168.1.20:49152/desc.xml", d);
    const std::string b = buildSetUriBody(d, "http://192.168.1.5:8089/stream/3?key=a&b=<x>", "News & <Weather>");
    CHECK(b.find("<CurrentURI>http://192.168.1.5:8089/stream/3?key=a&amp;b=&lt;x&gt;</CurrentURI>") != std::string::npos, "uri escaped: %s", b.c_str());
    CHECK(b.find("&lt;dc:title&gt;News &amp;amp; &amp;lt;Weather&amp;gt;") != std::string::npos, "title double escaped inside metadata");
    CHECK(b.find("<u:SetAVTransportURI xmlns:u=\"urn:schemas-upnp-org:service:AVTransport:1\">") != std::string::npos, "action element");
    const std::string req = buildSoapRequest(d, "Play", buildPlayBody(d));
    CHECK(req.find("POST /ctl HTTP/1.1\r\n") == 0 && req.find("SOAPACTION: \"urn:schemas-upnp-org:service:AVTransport:1#Play\"") != std::string::npos, "request head");
    CHECK(req.find("Content-Length: " + std::to_string(buildPlayBody(d).size())) != std::string::npos && req.find("<Speed>1</Speed>") != std::string::npos, "request body");
    CHECK(buildStopBody(d).find("<u:Stop ") != std::string::npos, "stop");
}

// a tiny server: one request per connection, handler returns the whole HTTP response
struct Server {
    sock_t ls = dect2::kBadSock; int port = 0; std::atomic<bool> stop{false}; std::thread th;
    template <class F> void start(F handler) {
        dect2::netInit();
        ls = socket(AF_INET, SOCK_STREAM, 0);
        int one = 1; setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, (const char*)&one, sizeof one);
        sockaddr_in a{}; a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); a.sin_port = 0;
        bind(ls, (sockaddr*)&a, sizeof a); listen(ls, 8);
        socklen_t l = sizeof a; getsockname(ls, (sockaddr*)&a, &l); port = ntohs(a.sin_port);
        th = std::thread([this, handler] {
            while (!stop) {
                fd_set fs; FD_ZERO(&fs); FD_SET(ls, &fs); timeval tv{0, 100000};
                if (select((int)ls + 1, &fs, nullptr, nullptr, &tv) <= 0) continue;
                sock_t c = accept(ls, nullptr, nullptr);
                if (c == dect2::kBadSock) continue;
                std::string req; char b[4096];
                while (true) {
                    long long n = dect2::sockRecv(c, b, sizeof b); if (n <= 0) break;
                    req.append(b, (size_t)n);
                    size_t he = req.find("\r\n\r\n");
                    if (he == std::string::npos) continue;
                    size_t cl = req.find("Content-Length: ");
                    size_t want = cl == std::string::npos ? 0 : (size_t)atoi(req.c_str() + cl + 16);
                    if (req.size() >= he + 4 + want) break;
                }
                const std::string resp = handler(req);
                dect2::sockSend(c, resp.data(), resp.size());
                dect2::sockClose(c);
            }
        });
    }
    ~Server() { stop = true; if (th.joinable()) th.join(); if (ls != dect2::kBadSock) dect2::sockClose(ls); }
};
static std::string ok(const std::string& body) { return "HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body; }

static void testLoopback() {
    std::atomic<int> fetched{0};
    Server stream;   // stands in for OnAir's network tuner
    stream.start([&](const std::string& req) { if (req.find("GET /stream/3?key=k ") == 0) fetched++; return ok("TSDATA"); });
    std::vector<std::string> log;
    std::mutex mu;
    std::string fetchedBody;
    Server renderer;
    renderer.start([&](const std::string& req) -> std::string {
        if (req.find("GET /desc.xml ") == 0) return ok(kDesc);
        if (req.find("POST /ctl ") == 0) {
            std::string action = req.find("#SetAVTransportURI\"") != std::string::npos ? "set" : req.find("#Play\"") != std::string::npos ? "play" : req.find("#Stop\"") != std::string::npos ? "stop" : "?";
            { std::lock_guard<std::mutex> g(mu); log.push_back(action); }
            if (action == "set") {   // the renderer now fetches the stream it was told about
                size_t a = req.find("<CurrentURI>"), b = req.find("</CurrentURI>");
                Url u; std::string e;
                if (a != std::string::npos && parseHttpUrl(req.substr(a + 12, b - a - 12), u)) {
                    dect2::cast::httpExchange(u.host, u.port, "GET " + u.path + " HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n", 2000, fetchedBody, e);
                }
            }
            if (action == "?") return "HTTP/1.1 500 Error\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
            return ok("<ok/>");
        }
        return "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
    });
    std::string xml, err;
    const std::string loc = "http://127.0.0.1:" + std::to_string(renderer.port) + "/desc.xml";
    CHECK(httpExchange("127.0.0.1", renderer.port, "GET /desc.xml HTTP/1.1\r\nConnection: close\r\n\r\n", 2000, xml, err) == 200, "fetch description: %s", err.c_str());
    Device d;
    CHECK(parseDescription(xml, loc, d), "loopback description");
    Caster c;
    CHECK(c.play(d, "http://127.0.0.1:" + std::to_string(stream.port) + "/stream/3?key=k", "Test", err), "play: %s", err.c_str());
    { std::lock_guard<std::mutex> g(mu); CHECK(log.size() == 2 && log[0] == "set" && log[1] == "play", "order of commands (%zu)", log.size()); }
    CHECK(fetched == 1 && fetchedBody == "TSDATA", "renderer fetched the stream (%d, %s)", fetched.load(), fetchedBody.c_str());
    CHECK(c.stop(d, err), "stop: %s", err.c_str());
    { std::lock_guard<std::mutex> g(mu); CHECK(log.size() == 3 && log[2] == "stop", "stop sent"); }
    Device bad = d; bad.controlPath = "/nope";
    CHECK(!c.play(bad, "http://127.0.0.1:1/x", "T", err) && !err.empty(), "a refusing device is reported");
    Device gone = d; gone.port = 1;
    CHECK(!c.stop(gone, err), "unreachable device");
}

static void testFormats() {
    const std::string resp = "<s:Envelope><s:Body><u:GetProtocolInfoResponse><Source></Source><Sink>http-get:*:audio/mpeg:*,http-get:*:application/vnd.apple.mpegurl:*,http-get:*:video/mp4:*</Sink></u:GetProtocolInfoResponse></s:Body></s:Envelope>";
    auto sk = parseSinkList(resp);
    CHECK(sk.size() == 3 && sk[1] == "http-get:*:application/vnd.apple.mpegurl:*", "sink list (%zu)", sk.size());
    CHECK(chooseFormat(sk) == Format::Hls, "HLS when no TS");
    sk.push_back("http-get:*:video/vnd.dlna.mpeg-tts:DLNA.ORG_PN=MPEG_TS_SD_EU");
    CHECK(chooseFormat(sk) == Format::Ts, "TS first");
    CHECK(chooseFormat({"http-get:*:audio/mpeg:*", "http-get:*:audio/x-wav:*"}) == Format::Audio, "audio only");
    CHECK(chooseFormat({"rtsp-rtp-udp:*:video/mpeg:*"}) == Format::None, "not http-get");
    CHECK(chooseFormat({}) == Format::Ts, "unknown = TS");
    CHECK(parseSinkList("<Sink>a&amp;b,</Sink>").size() == 1 && parseSinkList("<Sink>a&amp;b,</Sink>")[0] == "a&b", "entities");
    CHECK(buildDidl("http://x/", "T", "application/vnd.apple.mpegurl").find("video/mpeg") == std::string::npos, "mime in didl");
}

static void testCastProtocol() {
    CastMsg m{"sender-0", "receiver-0", "n", "{}"};
    const std::string exp = std::string("\x08\x00\x12\x08", 4) + "sender-0" + std::string("\x1a\x0a", 2) + "receiver-0" + std::string("\x22\x01", 2) + "n" + std::string("\x28\x00\x32\x02", 4) + "{}";
    CHECK(encodeCastMessage(m) == exp, "protobuf bytes");
    const std::string fr = frameCastMessage(m);
    CHECK(fr.size() == 4 + exp.size() && fr[0] == 0 && fr[3] == (char)exp.size() && fr.substr(4) == exp, "frame");
    CastMsg b;
    CHECK(decodeCastMessage(exp, b) && b.src == "sender-0" && b.dst == "receiver-0" && b.ns == "n" && b.payload == "{}", "decode");
    CHECK(!decodeCastMessage(exp.substr(0, exp.size() - 1), b) && !decodeCastMessage("\x12\xff\xff\xff\xff\x0f", b) && !decodeCastMessage("", b), "hostile");
    CHECK(ccLaunchPayload(1) == "{\"type\":\"LAUNCH\",\"appId\":\"CC1AD845\",\"requestId\":1}", "launch payload");
    CHECK(ccLoadPayload(2, "http://a/\"b", "video/mp2t", "T", "s").find("\"contentId\":\"http://a/\\\"b\"") != std::string::npos, "escaped url");
    std::string t, ss;
    CHECK(ccParseStatus("{\"status\":{\"applications\":[{\"appId\":\"CC1AD845\",\"sessionId\":\"S1\",\"transportId\":\"T1\"}]},\"type\":\"RECEIVER_STATUS\"}", t, ss) && t == "T1" && ss == "S1", "status");
    CHECK(!ccParseStatus("{\"status\":{}}", t, ss), "no app");
    // mDNS: a response with a compression pointer
    std::string r("\0\0\x84\0\0\0\0\4\0\0\0\0", 12);
    const std::string svcName = "\x0b_googlecast\x04_tcp\x05local";
    r += svcName + std::string("\0\0\x0c\0\1\0\0\0\x78\0\x0d", 11) + "\x0aLiving-abc" + std::string("\xC0\x0C", 2);   // PTR; the instance name starts at offset 46
    r += std::string("\xC0\x2E\0\x21\0\1\0\0\0\x78\0\x11\0\0\0\0\x1f\x49", 18) + std::string("\x03" "abc\x05local\0", 11);   // SRV, port 8009
    std::string txt = std::string("\x0e" "fn=Living Room", 15) + std::string("\x09" "id=abc123", 10);
    r += std::string("\xC0\x2E", 2) + std::string("\0\x10\0\1\0\0\0\x78\0", 9) + (char)txt.size() + txt;
    r += std::string("\x03" "abc\x05local\0", 11) + std::string("\0\1\0\1\0\0\0\x78\0\4\x7f\0\0\1", 14);
    std::vector<CcDevice> out;
    CHECK(parseMdnsResponse((const unsigned char*)r.data(), r.size(), out, true), "mdns parse");
    CHECK(out.size() == 1 && out[0].name == "Living Room" && out[0].host == "127.0.0.1" && out[0].port == 8009 && out[0].id == "abc123", "mdns fields (%zu)", out.size());
    out.clear();
    CHECK(!parseMdnsResponse((const unsigned char*)r.data(), r.size(), out, false), "loopback not allowed");
    CHECK(!parseMdnsResponse((const unsigned char*)"\0\0\x84\0\0\0\0\4\0\0\0\0\xC0\x0C", 14, out, true), "pointer loop");
    CHECK(buildMdnsQuery().size() == 12 + 24 + 4, "query size");
}

static bool readFrame(sock_t c, CastMsg& m) {
    unsigned char h[4];
    size_t g = 0;
    while (g < 4) { long long k = dect2::sockRecv(c, h + g, 4 - g); if (k <= 0) return false; g += (size_t)k; }
    const size_t n = h[0] << 24 | h[1] << 16 | h[2] << 8 | h[3];
    std::string b(n, 0);
    g = 0;
    while (g < n) { long long k = dect2::sockRecv(c, &b[g], n - g); if (k <= 0) return false; g += (size_t)k; }
    return decodeCastMessage(b, m);
}

static void testChromecastLoopback() {
    sock_t ls = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{}; a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); a.sin_port = 0;
    bind(ls, (sockaddr*)&a, sizeof a); listen(ls, 1);
    socklen_t al = sizeof a; getsockname(ls, (sockaddr*)&a, &al);
    std::vector<std::string> seen; std::string loadPayload; std::mutex mu;
    std::thread th([&] {
        sock_t c = accept(ls, nullptr, nullptr);
        CastMsg m;
        while (c != dect2::kBadSock && readFrame(c, m)) {
            { std::lock_guard<std::mutex> g(mu); seen.push_back(m.ns.substr(m.ns.rfind('.') + 1) + ":" + m.dst); if (m.ns.find(".media") != std::string::npos) loadPayload = m.payload; }
            std::string out;
            if (m.payload.find("LAUNCH") != std::string::npos)
                out = frameCastMessage({"receiver-0", "sender-0", "urn:x-cast:com.google.cast.receiver", "{\"type\":\"RECEIVER_STATUS\",\"status\":{\"applications\":[{\"appId\":\"CC1AD845\",\"sessionId\":\"S9\",\"transportId\":\"TR9\"}]}}"});
            else if (m.payload.find("\"LOAD\"") != std::string::npos)
                out = frameCastMessage({"TR9", "sender-0", "urn:x-cast:com.google.cast.media", "{\"type\":\"MEDIA_STATUS\",\"status\":[]}"});
            if (!out.empty()) dect2::sockSend(c, out.data(), out.size());
            if (m.payload.find("\"STOP\"") != std::string::npos) break;
        }
        if (c != dect2::kBadSock) dect2::sockClose(c);
    });
    Chromecaster cc; cc.plainForTest = true;
    CcDevice d; d.name = "Fake"; d.host = "127.0.0.1"; d.port = ntohs(a.sin_port);
    std::string err;
    CHECK(cc.play(d, "http://192.168.1.5:8089/hls/3/index.m3u8?key=k", "application/x-mpegURL", "OnAir", err), "chromecast play: %s", err.c_str());
    CHECK(cc.playing(), "playing");
    cc.stop();
    th.join();
    dect2::sockClose(ls);
    std::lock_guard<std::mutex> g(mu);
    CHECK(seen.size() >= 5 && !seen.empty() && seen[0] == "connection:receiver-0" && seen[1] == "receiver:receiver-0" && seen[2] == "connection:TR9" && seen[3] == "media:TR9", "conversation order (%zu)", seen.size());
    CHECK(loadPayload.find("\"streamType\":\"LIVE\"") != std::string::npos && loadPayload.find("x-mpegURL") != std::string::npos && loadPayload.find("\"sessionId\":\"S9\"") != std::string::npos, "LOAD payload");
    CHECK(!seen.empty() && seen.back() == "receiver:receiver-0", "STOP sent last");
}

int main() {
    testParsing();
    testSoap();
    testLoopback();
    testFormats();
    testCastProtocol();
    testChromecastLoopback();
    return testSummary("cast");
}
