// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/dvbnip/dvbnip_meta.h"
#include "dect2/common/xmlmini.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>

namespace dect2 {
namespace dvbnip {

const char* const kTypeGatewayConfig = "application/xml+dvb-mabr-session-configuration";
const char* const kTypeNif = "application/xml+dvb-nip-nif";
const char* const kTypeSif = "application/xml+dvb-nip-sif";
const char* const kTypeServiceList = "application/vnd.dvb.dvbisl+xml";
const char* const kTypeSlep = "application/xml+dvb-i-slep";

namespace {

using N = std::shared_ptr<XmlNode>;

std::string lower(std::string s) { for (auto& c : s) c = (char)tolower((unsigned char)c); return s; }
std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && isspace((unsigned char)s[a])) a++;
    while (b > a && isspace((unsigned char)s[b - 1])) b--;
    return s.substr(a, b - a);
}
N child(const N& n, const char* name) {
    if (!n) return nullptr;
    const std::string want = lower(name);
    for (auto& c : n->children) if (lower(c->local()) == want) return c;
    return nullptr;
}
std::vector<N> children(const N& n, const char* name) {
    std::vector<N> v;
    if (!n) return v;
    const std::string want = lower(name);
    for (auto& c : n->children) if (lower(c->local()) == want) v.push_back(c);
    return v;
}
std::string text(const N& n, const char* name) { auto c = child(n, name); return c ? trim(c->text) : std::string(); }
int intOf(const std::string& s, int def = -1) { return s.empty() ? def : (int)strtol(s.c_str(), nullptr, 10); }
double dblOf(const std::string& s) { return s.empty() ? 0.0 : strtod(s.c_str(), nullptr); }
std::string esc(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (c == '&') o += "&amp;"; else if (c == '<') o += "&lt;"; else if (c == '>') o += "&gt;"; else if (c == '"') o += "&quot;"; else o += c;
    }
    return o;
}
std::string el(const char* name, const std::string& v) { return v.empty() ? std::string() : std::string("<") + name + ">" + esc(v) + "</" + name + ">\n"; }
std::string eli(const char* name, int v) { return v < 0 ? std::string() : std::string("<") + name + ">" + std::to_string(v) + "</" + name + ">\n"; }
std::string fmt(double v) { char b[32]; snprintf(b, sizeof b, "%.10g", v); return b; }

void parseStream(const N& s, NifStream& o) {
    o.linkLayer = text(s, "LinkLayerFormat");
    o.providerName = text(s, "NIPStreamProviderName");
    o.carrierId = intOf(text(s, "NIPCarrierID"));
    o.linkId = intOf(text(s, "NIPLinkID"));
    o.serviceId = intOf(text(s, "NIPServiceID"));
    if (auto b = child(s, "BootstrapStream")) { o.bootstrap = true; o.bootstrapType = text(b, "BootstrapType"); o.bootstrapStatus = text(b, "Status"); }
    N d = child(s, "DVBS2X_NIPDeliveryParameters");
    if (d) o.s2x = true; else d = child(s, "DVBS2_NIPDeliveryParameters");
    if (!d) return;
    o.frequencyKHz = dblOf(text(d, "Frequency"));
    o.polarization = text(d, "Polarization");
    o.modulation = text(d, "Modulation_Type");
    o.rollOff = dblOf(text(d, "Roll_off"));
    o.symbolRateKs = dblOf(text(d, "SymbolRate"));
    o.fec = text(d, "FEC");
    o.receiverProfiles = text(d, "receiver_profiles");
    o.s2xMode = text(d, "S2X_mode");
    o.isi = intOf(text(d, "input_stream_identifier"));
}

void parseNetwork(const N& n, bool actual, Nif& out) {
    NifNetwork w;
    w.actual = actual;
    w.type = text(n, "NetworkType");
    w.name = text(n, "NetworkName");
    w.providerName = text(n, "NIPNetworkProviderName");
    w.networkId = intOf(text(n, "NIPNetworkID"));
    if (auto p = child(n, "SatellitePosition")) {
        const std::string o = text(p, "OrbitalPosition");
        if (!o.empty()) {
            w.hasPosition = true;
            w.orbitalPosition = dblOf(o);
            if (lower(text(p, "West_East_flag")) == "west") w.orbitalPosition = -w.orbitalPosition;
        }
    }
    for (auto& s : children(n, "NIPStream")) { NifStream x; parseStream(s, x); w.streams.push_back(x); }
    out.networks.push_back(w);
}

std::string streamXml(const NifStream& s) {
    std::string o = "<NIPStream>\n" + el("LinkLayerFormat", s.linkLayer) + el("NIPStreamProviderName", s.providerName) + eli("NIPCarrierID", s.carrierId) +
                    eli("NIPLinkID", s.linkId) + eli("NIPServiceID", s.serviceId);
    if (s.bootstrap) o += "<BootstrapStream>\n" + el("BootstrapType", s.bootstrapType) + el("Status", s.bootstrapStatus) + "</BootstrapStream>\n";
    const char* tag = s.s2x ? "DVBS2X_NIPDeliveryParameters" : "DVBS2_NIPDeliveryParameters";
    o += std::string("<") + tag + ">\n" + el("receiver_profiles", s.receiverProfiles) + el("S2X_mode", s.s2xMode);
    if (s.frequencyKHz > 0) o += el("Frequency", fmt(s.frequencyKHz));
    o += el("Polarization", s.polarization) + el("Modulation_Type", s.modulation);
    if (s.rollOff > 0) o += el("Roll_off", fmt(s.rollOff));
    if (s.symbolRateKs > 0) o += el("SymbolRate", fmt(s.symbolRateKs));
    o += el("FEC", s.fec) + eli("input_stream_identifier", s.isi) + "</" + tag + ">\n</NIPStream>\n";
    return o;
}

} // namespace

bool parseNif(const std::string& xml, Nif& out) {
    auto r = parseXml(xml);
    if (!r || lower(r->local()) != "networkinformationfile") return false;
    out = Nif();
    out.version = text(r, "VersionUpdate");
    out.type = text(r, "NIFType");
    for (auto& n : r->children) {
        const std::string l = lower(n->local());
        if (l == "actualbroadcastnetwork") parseNetwork(n, true, out);
        else if (l == "otherbroadcastnetwork") parseNetwork(n, false, out);
    }
    return true;
}

std::string buildNif(const Nif& n) {
    std::string o = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<NetworkInformationFile xmlns=\"urn:dvb:metadata:nativeip:2023\" xmlns:tva=\"urn:tva:metadata:2019\">\n";
    o += el("VersionUpdate", n.version) + el("NIFType", n.type);
    for (const NifNetwork& w : n.networks) {
        const char* tag = w.actual ? "ActualBroadcastNetwork" : "OtherBroadcastNetwork";
        o += std::string("<") + tag + ">\n" + el("NetworkType", w.type) + el("NetworkName", w.name) + el("NIPNetworkProviderName", w.providerName);
        if (w.hasPosition) {
            char b[32];
            snprintf(b, sizeof b, "%05.1f", std::fabs(w.orbitalPosition));
            o += std::string("<SatellitePosition>\n<OrbitalPosition>") + b + "</OrbitalPosition>\n<West_East_flag>" + (w.orbitalPosition < 0 ? "West" : "East") + "</West_East_flag>\n</SatellitePosition>\n";
        }
        o += eli("NIPNetworkID", w.networkId);
        for (const NifStream& s : w.streams) o += streamXml(s);
        o += std::string("</") + tag + ">\n";
    }
    return o + "</NetworkInformationFile>\n";
}

bool parseSif(const std::string& xml, Sif& out) {
    auto r = parseXml(xml);
    if (!r || lower(r->local()) != "serviceinformationfile") return false;
    out = Sif();
    out.version = text(r, "VersionUpdate");
    out.providerName = text(r, "NIPNetworkProviderName");
    for (auto& b : children(r, "BroadcastMediaStream")) {
        SifStream s;
        s.networkId = intOf(text(b, "NIPNetworkID"));
        s.carrierId = intOf(text(b, "NIPCarrierID"));
        s.linkId = intOf(text(b, "NIPLinkID"));
        s.serviceId = intOf(text(b, "NIPServiceID"));
        if (auto m = child(b, "BroadcastMedia")) {
            for (auto& u : children(m, "URI")) s.uris.push_back(trim(u->text));
            for (auto& a : children(m, "InteractiveApplications")) { const std::string u = text(a, "ApplicationURI"); if (!u.empty()) s.applications.push_back(u); }
        }
        out.streams.push_back(s);
    }
    return true;
}

std::string buildSif(const Sif& s) {
    std::string o = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<ServiceInformationFile xmlns=\"urn:dvb:metadata:nativeip:2023\">\n" + el("VersionUpdate", s.version) + el("NIPNetworkProviderName", s.providerName);
    for (const SifStream& b : s.streams) {
        o += "<BroadcastMediaStream>\n" + eli("NIPNetworkID", b.networkId) + eli("NIPCarrierID", b.carrierId) + eli("NIPLinkID", b.linkId) + eli("NIPServiceID", b.serviceId) + "<BroadcastMedia>\n";
        for (auto& u : b.uris) o += el("URI", u);
        for (auto& a : b.applications) o += "<InteractiveApplications>\n" + el("ApplicationURI", a) + "</InteractiveApplications>\n";
        o += "</BroadcastMedia>\n</BroadcastMediaStream>\n";
    }
    return o + "</ServiceInformationFile>\n";
}

bool parseServiceList(const std::string& xml, DvbiServiceList& out) {
    auto r = parseXml(xml);
    if (!r || lower(r->local()) != "servicelist") return false;
    out = DvbiServiceList();
    out.name = text(r, "Name");
    out.provider = text(r, "ProviderName");
    out.version = r->attr("version");
    for (auto& s : children(r, "Service")) {
        DvbiService x;
        x.uniqueId = text(s, "UniqueIdentifier");
        x.name = text(s, "ServiceName");
        x.provider = text(s, "ProviderName");
        if (auto t = child(s, "ServiceType")) x.serviceType = t->attr("href");
        if (auto i = child(s, "ServiceInstance")) {
            x.displayName = text(i, "DisplayName");
            x.sourceType = text(i, "SourceType");
            if (auto d = child(i, "DASHDeliveryParameters")) if (auto u = child(d, "UriBasedLocation")) x.uri = text(u, "URI");
            if (x.name.empty()) x.name = text(i, "ServiceName");
        }
        if (x.name.empty()) x.name = x.displayName;
        out.services.push_back(x);
    }
    return true;
}

std::string buildServiceList(const DvbiServiceList& l) {
    std::string o = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<ServiceList xmlns=\"urn:dvb:metadata:servicediscovery:2019\" xmlns:tva=\"urn:tva:metadata:2019\"";
    if (!l.version.empty()) o += " version=\"" + esc(l.version) + "\"";
    o += ">\n" + el("Name", l.name) + el("ProviderName", l.provider);
    for (const DvbiService& s : l.services) {
        o += "<Service version=\"1\">\n" + el("UniqueIdentifier", s.uniqueId) + "<ServiceInstance priority=\"1\">\n" + el("DisplayName", s.displayName) + el("SourceType", s.sourceType);
        if (!s.uri.empty()) o += "<DASHDeliveryParameters>\n<UriBasedLocation contentType=\"application/dash+xml\">\n" + el("URI", s.uri) + "</UriBasedLocation>\n</DASHDeliveryParameters>\n";
        o += "</ServiceInstance>\n" + el("ServiceName", s.name) + el("ProviderName", s.provider);
        if (!s.serviceType.empty()) o += "<ServiceType href=\"" + esc(s.serviceType) + "\"/>\n";
        o += "</Service>\n";
    }
    return o + "</ServiceList>\n";
}

bool parseGatewayConfig(const std::string& xml, GatewayConfig& out) {
    auto r = parseXml(xml);
    if (!r || lower(r->local()) != "multicastgatewayconfiguration") return false;
    out = GatewayConfig();
    for (auto& t : r->children) {
        const std::string l = lower(t->local());
        if (l.find("transportsession") == std::string::npos) continue;
        GwSession s;
        s.gatewayConfig = l.find("gatewayconfiguration") != std::string::npos;
        if (auto p = child(t, "TransportProtocol")) {
            const std::string id = p->attr("protocolIdentifier");
            const size_t c = id.rfind(':');
            s.protocol = c == std::string::npos ? id : id.substr(c + 1);
        }
        if (auto e = child(t, "EndpointAddress")) {
            s.source = text(e, "NetworkSourceAddress");
            s.group = text(e, "NetworkDestinationGroupAddress");
            s.port = intOf(text(e, "TransportDestinationPort"), 0);
            std::string id = text(e, "MediaTransportSessionIdentfier");   // the standard's spelling
            if (id.empty()) id = text(e, "MediaTransportSessionIdentifier");
            if (!id.empty()) s.tsi = strtoll(id.c_str(), nullptr, 10);
        }
        if (auto b = child(t, "BitRate")) s.maxBitrate = strtoull(b->attr("maximum", "0").c_str(), nullptr, 10);
        if (!s.group.empty()) out.sessions.push_back(s);
    }
    return true;
}

std::string buildGatewayConfig(const GatewayConfig& g) {
    std::string o = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<MulticastGatewayConfiguration xmlns=\"urn:dvb:metadata:MulticastSessionConfiguration:2019\" validityPeriod=\"P1D\">\n";
    for (const GwSession& s : g.sessions) {
        const char* tag = s.gatewayConfig ? "MulticastGatewayConfigurationTransportSession" : "MulticastTransportSession";
        o += std::string("<") + tag + ">\n<TransportProtocol protocolIdentifier=\"urn:dvb:metadata:cs:MulticastTransportProtocolCS:2019:" + s.protocol + "\" protocolVersion=\"1\"/>\n<EndpointAddress>\n" +
             el("NetworkSourceAddress", s.source) + el("NetworkDestinationGroupAddress", s.group) + eli("TransportDestinationPort", s.port);
        if (s.tsi >= 0) o += "<MediaTransportSessionIdentfier>" + std::to_string(s.tsi) + "</MediaTransportSessionIdentfier>\n";
        o += "</EndpointAddress>\n";
        if (s.maxBitrate) o += "<BitRate maximum=\"" + std::to_string(s.maxBitrate) + "\"/>\n";
        o += std::string("</") + tag + ">\n";
    }
    return o + "</MulticastGatewayConfiguration>\n";
}

std::string documentKind(const std::string& xml) {
    auto r = parseXml(xml);
    if (!r) return "";
    const std::string l = lower(r->local());
    if (l == "networkinformationfile") return "nif";
    if (l == "serviceinformationfile") return "sif";
    if (l == "servicelist") return "servicelist";
    if (l == "multicastgatewayconfiguration") return "gateway";
    if (l == "servicelistentrypoints") return "slep";
    return "";
}

} // namespace dvbnip
} // namespace dect2
