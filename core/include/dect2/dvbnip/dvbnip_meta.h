// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The signalling documents of the DVB-NIP announcement channel (ETSI TS 103 876 clause 8): Network Information File, Service Information File,
// DVB-I service lists (ETSI TS 103 770) and the multicast gateway configuration of DVB-MABR (ETSI TS 103 769 clause 10). Parsers read the elements
// the standard defines (element names are matched without case and without namespace prefixes); writers produce documents of the same shape for tests.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace dect2 {
namespace dvbnip {

// Content-Type values of the announcement channel documents (table 8.2.5-1)
extern const char* const kTypeGatewayConfig;   // application/xml+dvb-mabr-session-configuration
extern const char* const kTypeNif;             // application/xml+dvb-nip-nif
extern const char* const kTypeSif;             // application/xml+dvb-nip-sif
extern const char* const kTypeServiceList;     // application/vnd.dvb.dvbisl+xml
extern const char* const kTypeSlep;            // application/xml+dvb-i-slep

struct NifStream {
    std::string linkLayer;                     // "GSE-Lite", "TS"
    std::string providerName;
    int carrierId = -1, linkId = -1, serviceId = -1;
    bool bootstrap = false;
    std::string bootstrapType, bootstrapStatus;
    bool s2x = false;                          // DVBS2X_NIPDeliveryParameters
    double frequencyKHz = 0;                   // as signalled (the L-band IF in the examples)
    std::string polarization, modulation, fec, receiverProfiles, s2xMode;
    double rollOff = 0, symbolRateKs = 0;
    int isi = -1;                              // input_stream_identifier
};
struct NifNetwork {
    bool actual = false;                       // ActualBroadcastNetwork (the one being received) or OtherBroadcastNetwork
    std::string type, name, providerName;
    double orbitalPosition = 0;                // degrees, west negative
    bool hasPosition = false;
    int networkId = -1;
    std::vector<NifStream> streams;
};
struct Nif {
    std::string version, type;                 // VersionUpdate, NIFType
    std::vector<NifNetwork> networks;
};
bool parseNif(const std::string& xml, Nif& out);
std::string buildNif(const Nif& n);

struct SifStream {
    int networkId = -1, carrierId = -1, linkId = -1, serviceId = -1;
    std::vector<std::string> uris;             // service lists, manifests, content guides
    std::vector<std::string> applications;     // InteractiveApplications/ApplicationURI
};
struct Sif {
    std::string version, providerName;
    std::vector<SifStream> streams;
};
bool parseSif(const std::string& xml, Sif& out);
std::string buildSif(const Sif& s);

struct DvbiService {
    std::string uniqueId, name, provider, displayName, sourceType, uri, serviceType;
};
struct DvbiServiceList {
    std::string name, provider, version;
    std::vector<DvbiService> services;
};
bool parseServiceList(const std::string& xml, DvbiServiceList& out);
std::string buildServiceList(const DvbiServiceList& l);

struct GwSession {
    std::string protocol;                      // "FLUTE" or "ROUTE"
    std::string source, group;                 // NetworkSourceAddress, NetworkDestinationGroupAddress
    int port = 0;
    int64_t tsi = -1;                          // MediaTransportSessionIdentifier, -1 not given
    uint64_t maxBitrate = 0;
    bool gatewayConfig = false;                // the session that carries the gateway configuration (the other sessions carry media)
};
struct GatewayConfig {
    std::vector<GwSession> sessions;
};
bool parseGatewayConfig(const std::string& xml, GatewayConfig& out);
std::string buildGatewayConfig(const GatewayConfig& g);

// What kind of document it is, from the root element: "nif", "sif", "servicelist", "gateway", "slep" or "" (not one of these)
std::string documentKind(const std::string& xml);

} // namespace dvbnip
} // namespace dect2
