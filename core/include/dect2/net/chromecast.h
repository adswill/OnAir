// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Cast to a Chromecast (Cast v2): finds devices by mDNS (_googlecast._tcp), opens TLS to port 8009, launches the Default Media Receiver and loads
// a stream address. Needs the optional TLS library (available()). Discovery sends one mDNS query, only when discover() is called, on private interfaces.
// The messages are CastMessage protobufs written by hand (no protobuf library); everything but the sockets is pure and tested byte for byte.
#pragma once
#include <atomic>
#include <memory>
#include <string>
#include <vector>

namespace dect2::cast {

struct CcDevice { std::string name, host, id, model; int port = 8009; };

struct CastMsg { std::string src, dst, ns, payload; };
std::string encodeCastMessage(const CastMsg& m);                   // protobuf bytes (no length prefix)
bool decodeCastMessage(const std::string& bytes, CastMsg& out);    // false for anything malformed or not a string payload
std::string frameCastMessage(const CastMsg& m);                    // 4-byte big-endian length, then the protobuf

std::string buildMdnsQuery();                                      // PTR _googlecast._tcp.local
// Collects Chromecasts from an mDNS response (PTR + SRV + TXT + A, name compression handled). Hostile input is safe. Private IPv4 only unless allowLoopback.
bool parseMdnsResponse(const unsigned char* d, size_t n, std::vector<CcDevice>& out, bool allowLoopback = false);

// JSON payloads of the conversation
extern const char* const kCcAppDefaultMedia;                       // CC1AD845
std::string ccConnectPayload();
std::string ccLaunchPayload(int requestId);
std::string ccLoadPayload(int requestId, const std::string& url, const std::string& contentType, const std::string& title, const std::string& sessionId);
std::string ccStopPayload(int requestId, const std::string& sessionId);
// transportId / sessionId of the Default Media Receiver in a RECEIVER_STATUS payload; false when it is not running
bool ccParseStatus(const std::string& payload, std::string& transportId, std::string& sessionId);

class Chromecaster {
public:
    Chromecaster();
    ~Chromecaster();
    static bool available();               // the TLS library is in this build
    void discover();                       // about 3 s in the background
    bool searching() const;
    std::vector<CcDevice> devices() const;
    // Blocking, up to about 20 s. contentType: application/x-mpegURL (HLS) or video/mp2t. Keeps the connection (heartbeat) until stop().
    bool play(const CcDevice& d, const std::string& url, const std::string& contentType, const std::string& title, std::string& err);
    void stop();
    bool playing() const;
    bool plainForTest = false;             // tests only: no TLS
private:
    struct Impl;
    std::unique_ptr<Impl> p_;
};

}   // namespace dect2::cast
