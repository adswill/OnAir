// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Cast to a TV or speaker: finds UPnP / DLNA media renderers on the home network (SSDP) and tells one of them to play an address
// (SOAP SetAVTransportURI, then Play). OnAir itself serves the programme (the network tuner); the renderer fetches it.
// Nothing is sent until discover() is called, i.e. until the user opens Cast. Private IPv4 addresses on this network only.
// Chromecast (Cast v2) is in dect2/net/chromecast.h; it needs the optional TLS library.
#pragma once
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace dect2::cast {

struct Url { std::string host, path = "/"; int port = 80; };
bool parseHttpUrl(const std::string& u, Url& out);   // http:// only; false for anything else

struct Device {
    std::string name;          // friendlyName
    std::string location;      // the description address the device announced
    std::string host; int port = 80;
    std::string controlPath;   // AVTransport controlURL, path part
    std::string serviceType;   // e.g. urn:schemas-upnp-org:service:AVTransport:1
    std::string connPath;      // ConnectionManager controlURL, path part (empty when the device has none)
    std::string connType;      // e.g. urn:schemas-upnp-org:service:ConnectionManager:1
};

// What a renderer can play, from its ConnectionManager GetProtocolInfo Sink list. Ts: MPEG transport stream, Hls: an HLS playlist, Audio: audio formats only.
enum class Format { Ts, Hls, Audio, None };
std::vector<std::string> parseSinkList(const std::string& soapResponse);   // the protocolInfo entries of a GetProtocolInfo reply (XML entities decoded)
// Prefers Ts, then Hls, then Audio. An empty list (the device has no ConnectionManager, or the answer was unusable) means Ts, as before.
Format chooseFormat(const std::vector<std::string>& sinks, bool wantVideo = true);
const char* mimeFor(Format f);   // the MIME type to announce in the DIDL for that format
std::string buildProtocolInfoBody(const Device& d);   // ConnectionManager GetProtocolInfo
std::string buildConnRequest(const Device& d, const std::string& action, const std::string& body);

struct SsdpReply { std::string st, usn, location; };

std::string buildMSearch(const std::string& st = "urn:schemas-upnp-org:device:MediaRenderer:1", int mx = 2);
bool parseSsdpReply(const std::string& datagram, SsdpReply& out);   // false for anything that is not a 200 OK with a LOCATION
// Reads the friendly name and the AVTransport service out of a UPnP device description. False when there is no AVTransport service.
bool parseDescription(const std::string& xml, const std::string& locationUrl, Device& out);
// A description address is trusted only when it is a private IPv4 address (never a public host, never a name).
bool locationAllowed(const std::string& locationUrl, bool allowLoopback = false);

std::string xmlEscape(const std::string& s);
std::string buildDidl(const std::string& uri, const std::string& title, const std::string& mime = "video/mpeg");
std::string buildSoapBody(const std::string& serviceType, const std::string& action, const std::string& argsXml);
std::string buildSetUriBody(const Device& d, const std::string& uri, const std::string& title, const std::string& mime = "video/mpeg");
std::string buildPlayBody(const Device& d);
std::string buildStopBody(const Device& d);
std::string buildSoapRequest(const Device& d, const std::string& action, const std::string& body);   // the full HTTP request text

// One blocking HTTP exchange (Connection: close). Returns the status code, or 0 with err set. `response` gets the body.
int httpExchange(const std::string& host, int port, const std::string& request, int timeoutMs, std::string& response, std::string& err);

class Caster {
public:
    Caster();
    ~Caster();
    void discover();                       // starts a search in the background (about 4 s); ignored while one runs
    bool searching() const;
    std::vector<Device> devices() const;
    bool play(const Device& d, const std::string& streamUrl, const std::string& title, std::string& err);   // blocking, a few seconds at most
    bool stop(const Device& d, std::string& err);
    // Asks the renderer what it plays (GetProtocolInfo). An empty list with err empty means it has no ConnectionManager.
    bool sinks(const Device& d, std::vector<std::string>& out, std::string& err);
    // Picks the stream address by what the renderer plays: tsUrl for Ts, hlsUrl for Hls. Fails with a plain message for an audio-only device.
    bool playBest(const Device& d, const std::string& tsUrl, const std::string& hlsUrl, const std::string& title, Format& used, std::string& err);
private:
    struct Impl;
    std::unique_ptr<Impl> p_;
};

}   // namespace dect2::cast
