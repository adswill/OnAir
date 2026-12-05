// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/dvbnip/dvbnip_gen.h"
#include "dect2/dvbnip/dvbnip_flute.h"
#include "dect2/dvbs/dvbs_ip.h"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <mutex>

namespace dect2 {
namespace dvbnip {

std::vector<std::vector<uint8_t>> alcPackets(const AlcParams& p, uint64_t toi, const uint8_t* data, size_t n, bool fdt, uint32_t E, uint32_t B) {
    std::vector<std::vector<uint8_t>> out;
    BlockPlan bp;
    if (!planBlocks(n, B, E, bp)) return out;
    const bool wideTsi = p.tsi > 0xFFFF;
    const bool wideToi = p.toiBits > 16;
    const size_t tsiBytes = wideTsi ? 6 : 2, toiBytes = wideToi ? 6 : 2;
    const bool fti = p.fti || fdt;   // an FDT instance always carries the OTI: its size is not known otherwise
    const size_t extBytes = (fdt ? 4u : 0u) + (fti ? 12u : 0u);
    const size_t hdr = 8 + tsiBytes + toiBytes + extBytes;
    for (uint64_t sbn = 0; sbn < bp.N; sbn++)
        for (uint64_t esi = 0; esi < bp.symbols(sbn); esi++) {
            const uint64_t start = (bp.firstSymbol(sbn) + esi) * E;
            const size_t len = (size_t)std::min<uint64_t>(E, n - start);
            const bool last = sbn + 1 == bp.N && esi + 1 == bp.symbols(sbn);
            std::vector<uint8_t> b;
            b.reserve(hdr + 4 + len);
            b.push_back(0x10);
            b.push_back((uint8_t)((wideTsi ? 0x80 : 0) | (wideToi ? 0x20 : 0) | 0x10 | (last ? 1 : 0)));
            b.push_back((uint8_t)(hdr / 4));
            b.push_back(0);
            for (int i = 0; i < 4; i++) b.push_back(0);   // CCI
            for (size_t i = 0; i < tsiBytes; i++) b.push_back((uint8_t)(p.tsi >> (8 * (tsiBytes - 1 - i))));
            for (size_t i = 0; i < toiBytes; i++) b.push_back((uint8_t)(toi >> (8 * (toiBytes - 1 - i))));
            if (fdt) { b.push_back(192); b.push_back((uint8_t)(0x10 | ((p.fdtInstance >> 16) & 0x0F))); b.push_back((uint8_t)(p.fdtInstance >> 8)); b.push_back((uint8_t)p.fdtInstance); }
            if (fti) {
                b.push_back(64); b.push_back(3);
                for (int i = 5; i >= 0; i--) b.push_back((uint8_t)((uint64_t)n >> (8 * i)));
                b.push_back((uint8_t)(E >> 8)); b.push_back((uint8_t)E);
                b.push_back((uint8_t)(B >> 8)); b.push_back((uint8_t)B);
            }
            b.push_back((uint8_t)(sbn >> 8)); b.push_back((uint8_t)sbn); b.push_back((uint8_t)(esi >> 8)); b.push_back((uint8_t)esi);
            b.insert(b.end(), data + start, data + start + len);
            out.push_back(std::move(b));
        }
    return out;
}

std::string FluteSender::fdt() const {
    std::string o = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<FDT-Instance xmlns=\"urn:IETF:metadata:2005:FLUTE:FDT\" xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\" "
                    "xmlns:sv=\"urn:3gpp:metadata:2009:MBMS:schemaVersion\" Expires=\"3911896521\" FEC-OTI-FEC-Encoding-ID=\"" + std::to_string(p_.fecId) +
                    "\" FEC-OTI-FEC-Instance-ID=\"0\" FEC-OTI-Maximum-Source-Block-Length=\"" + std::to_string(p_.B) + "\" FEC-OTI-Encoding-Symbol-Length=\"" + std::to_string(p_.E) + "\">\n";
    for (const AlcFile& f : files_) {
        const uint32_t E = f.E ? f.E : p_.E, B = f.B ? f.B : p_.B;
        o += "<File Content-Location=\"" + f.location + "\" TOI=\"" + std::to_string(f.toi) + "\" Content-Length=\"" + std::to_string(f.data.size()) +
             "\" Transfer-Length=\"" + std::to_string(f.data.size()) + "\" Content-Type=\"" + f.type + "\" Content-Encoding=\"null\"";
        if (f.md5) o += " Content-MD5=\"" + md5Base64(f.data.data(), f.data.size()) + "\"";
        o += " FEC-OTI-FEC-Encoding-ID=\"" + std::to_string(p_.fecId) + "\" FEC-OTI-Maximum-Source-Block-Length=\"" + std::to_string(B) + "\" FEC-OTI-Encoding-Symbol-Length=\"" + std::to_string(E) + "\">\n";
        o += "<sv:delimiter>0</sv:delimiter>\n</File>\n";
    }
    return o + "<sv:schemaVersion>4</sv:schemaVersion>\n</FDT-Instance>\n";
}

std::vector<std::vector<uint8_t>> FluteSender::cycle(bool fdtFirst) const {
    std::vector<std::vector<uint8_t>> out;
    const std::string x = fdt();
    auto f = alcPackets(p_, 0, (const uint8_t*)x.data(), x.size(), true, p_.E, p_.B);
    if (fdtFirst) out.insert(out.end(), f.begin(), f.end());
    for (const AlcFile& a : files_) {
        auto v = alcPackets(p_, a.toi, a.data.data(), a.data.size(), false, a.E ? a.E : p_.E, a.B ? a.B : p_.B);
        out.insert(out.end(), v.begin(), v.end());
    }
    if (!fdtFirst) out.insert(out.end(), f.begin(), f.end());
    return out;
}

// ------------------------------------------------------------------ carousel

struct NipCarousel::Impl {
    std::vector<std::vector<uint8_t>> ip;
    GseKind kind;
    dvbsip::GseEncapsulator enc;
    size_t pos = 0;
    uint64_t sent = 0;
    std::mutex mu;
};

static void ipv4(const std::string& s, uint8_t out[4]) {
    unsigned a = 0, b = 0, c = 0, d = 0;
    sscanf(s.c_str(), "%u.%u.%u.%u", &a, &b, &c, &d);
    out[0] = (uint8_t)a; out[1] = (uint8_t)b; out[2] = (uint8_t)c; out[3] = (uint8_t)d;
}

NipCarousel::NipCarousel(std::vector<NipDatagram> d, GseKind kind) : p_(std::make_shared<Impl>()) {
    p_->kind = kind;
    for (const NipDatagram& x : d) {
        uint8_t s[4], t[4];
        ipv4(x.src, s); ipv4(x.dst, t);
        p_->ip.push_back(dvbsip::buildUdpV4(s, t, x.sport, x.dport, x.payload, true));
    }
}
NipCarousel::~NipCarousel() = default;

uint64_t NipCarousel::sent() const { std::lock_guard<std::mutex> lk(p_->mu); return p_->sent; }

std::function<std::vector<uint8_t>(size_t)> NipCarousel::field() {
    std::shared_ptr<Impl> p = p_;
    return [p](size_t bytes) {
        std::lock_guard<std::mutex> lk(p->mu);
        if (p->ip.empty()) return std::vector<uint8_t>(bytes, 0);
        if (p->kind == GseKind::Lite) {
            std::vector<uint8_t> out;
            for (;;) {
                const std::vector<uint8_t>& ip = p->ip[p->pos % p->ip.size()];
                const size_t body = 2 + ip.size();
                if (out.size() + 2 + body > bytes || body > 4095) break;
                const unsigned h = 0x8000u | 0x4000u | (2u << 12) | (unsigned)body;   // start and end, no label: a whole PDU, never fragmented
                out.push_back((uint8_t)(h >> 8)); out.push_back((uint8_t)h);
                out.push_back(0x08); out.push_back(0x00);
                out.insert(out.end(), ip.begin(), ip.end());
                p->pos++; p->sent++;
            }
            out.resize(bytes, 0);
            return out;
        }
        while (p->enc.queued() < 8) { p->enc.push(0x0800, dvbsip::Label(), p->ip[p->pos % p->ip.size()]); p->pos++; p->sent++; }
        return p->kind == GseKind::Hem ? p->enc.packets(bytes) : p->enc.fill(bytes);
    };
}

// ------------------------------------------------------------------ the test stream

static std::vector<uint8_t> noiseBytes(size_t n, uint32_t seed) {
    std::vector<uint8_t> v(n);
    uint32_t s = seed * 2654435761u + 1;
    for (auto& b : v) { s = s * 1664525u + 1013904223u; b = (uint8_t)(s >> 24); }
    return v;
}
static std::vector<uint8_t> bytesOf(const std::string& s) { return std::vector<uint8_t>(s.begin(), s.end()); }

NipTestStream makeTestStream() {
    NipTestStream t;
    t.nif.version = "2024-09-01T10:00:00Z";
    t.nif.type = "Physical Network";
    NifNetwork n;
    n.actual = true; n.type = "Satellite"; n.name = "TestSat"; n.providerName = "OnAir SDR Test"; n.hasPosition = true; n.orbitalPosition = 19.2; n.networkId = 1;
    NifStream a;
    a.linkLayer = "GSE-Lite"; a.providerName = "Test A"; a.carrierId = 1021; a.linkId = 0; a.serviceId = 0; a.s2x = true; a.receiverProfiles = "Broadcast services"; a.s2xMode = "S2X";
    a.frequencyKHz = 1152300; a.polarization = "horizontal"; a.rollOff = 0.25; a.symbolRateKs = 22000; a.isi = 0;
    NifStream b;
    b.linkLayer = "TS"; b.providerName = "Test B"; b.carrierId = 1028; b.linkId = 0; b.serviceId = 100; b.bootstrap = true; b.bootstrapType = "Physical Network"; b.bootstrapStatus = "Active";
    b.frequencyKHz = 1162700; b.polarization = "vertical"; b.modulation = "8PSK"; b.rollOff = 0.25; b.symbolRateKs = 30000; b.fec = "5/6"; b.isi = 0;
    n.streams = {a, b};
    t.nif.networks.push_back(n);
    NifNetwork o;
    o.actual = false; o.type = "Satellite"; o.name = "Other"; o.providerName = "Other Op"; o.hasPosition = true; o.orbitalPosition = -13.0; o.networkId = 318;
    NifStream c;
    c.linkLayer = "GSE-Lite"; c.carrierId = 500; c.linkId = 0; c.serviceId = 0; c.frequencyKHz = 1000000; c.polarization = "horizontal"; c.modulation = "QPSK"; c.fec = "3/4"; c.symbolRateKs = 27500;
    o.streams = {c};
    t.nif.networks.push_back(o);

    t.sif.version = "2024-09-01T10:00:00Z";
    t.sif.providerName = "OnAir SDR Test";
    SifStream s;
    s.networkId = 1; s.carrierId = 1021; s.linkId = 0; s.serviceId = 0;
    s.uris = {"https://dvb.gw/test.example/list.xml", "https://dvb.gw/test.example/one.mpd"};
    s.applications = {"https://dvb.gw/test.example/app.xml"};
    t.sif.streams.push_back(s);

    t.list.name = "Test FTA"; t.list.provider = "OnAir SDR Test"; t.list.version = "1";
    for (int i = 1; i <= 2; i++) {
        DvbiService x;
        x.uniqueId = "tag:test.example,2024:svc" + std::to_string(i);
        x.name = x.displayName = i == 1 ? "Test One HD" : "Test Two";
        x.provider = "Test Provider";
        x.sourceType = "urn:dvb:metadata:source:dvb-dash";
        x.uri = "https://dvb.gw/test.example/" + std::string(i == 1 ? "one" : "two") + ".mpd";
        x.serviceType = "urn:dvb:metadata:cs:ServiceTypeCS:2019:linear";
        t.list.services.push_back(x);
    }

    GwSession cfg;
    cfg.protocol = "FLUTE"; cfg.source = t.cfgSource; cfg.group = t.cfgGroup; cfg.port = t.cfgPort; cfg.tsi = 1; cfg.maxBitrate = 200000; cfg.gatewayConfig = true;
    t.bootstrap.sessions.push_back(cfg);
    t.config.sessions.push_back(cfg);
    GwSession med;
    med.protocol = "FLUTE"; med.source = t.mediaSource; med.group = t.mediaGroup; med.port = t.mediaPort; med.tsi = 2; med.maxBitrate = 3000000;
    t.config.sessions.push_back(med);

    auto add = [](std::vector<AlcFile>& v, const char* loc, const char* type, std::vector<uint8_t> data, uint32_t E = 0, uint32_t B = 0) {
        AlcFile f; f.location = loc; f.type = type; f.toi = v.size() + 1; f.data = std::move(data); f.E = E; f.B = B; v.push_back(std::move(f));
    };
    add(t.announce, "urn:dvb:metadata:cs:NativeIPMulticastTransportObjectTypeCS:2023:bootstrap", kTypeGatewayConfig, bytesOf(buildGatewayConfig(t.bootstrap)));
    add(t.announce, "urn:dvb:metadata:nativeip:NetworkInformationFile", kTypeNif, bytesOf(buildNif(t.nif)));
    add(t.announce, "urn:dvb:metadata:nativeip:ServiceInformationFile", kTypeSif, bytesOf(buildSif(t.sif)));
    add(t.announce, "https://dvb.gw/test.example/list.xml", kTypeServiceList, bytesOf(buildServiceList(t.list)));
    add(t.configFiles, "urn:dvb:metadata:cs:MulticastTransportObjectTypeCS:2021:gateway-configuration", kTypeGatewayConfig, bytesOf(buildGatewayConfig(t.config)));
    add(t.mediaFiles, "https://dvb.gw/test.example/one.mpd", "application/dash+xml",
        bytesOf("<?xml version=\"1.0\"?>\n<MPD xmlns=\"urn:mpeg:dash:schema:mpd:2011\" type=\"dynamic\" profiles=\"urn:dvb:dash:profile:dvb-dash:2014\"><Period id=\"1\"><AdaptationSet mimeType=\"video/mp4\"/></Period></MPD>\n"));
    add(t.mediaFiles, "https://dvb.gw/test.example/one/init.mp4", "video/mp4", noiseBytes(6100, 11));
    add(t.mediaFiles, "https://dvb.gw/test.example/one/seg1.m4s", "video/mp4", noiseBytes(26000, 12), 1000, 9);   // three source blocks
    return t;
}

std::vector<NipDatagram> carouselDatagrams(const NipTestStream& t, const AlcParams& announceParams, const AlcParams& otherParams, bool fdtFirst) {
    std::vector<NipDatagram> out;
    auto add = [&](const std::vector<AlcFile>& files, const AlcParams& p, const std::string& src, const std::string& dst, int port) {
        FluteSender s(p);
        for (const AlcFile& f : files) s.add(f);
        for (auto& pk : s.cycle(fdtFirst)) { NipDatagram d; d.src = src; d.dst = dst; d.dport = (uint16_t)port; d.payload = std::move(pk); out.push_back(std::move(d)); }
    };
    AlcParams a = announceParams;
    a.tsi = 0;
    AlcParams c = otherParams, m = otherParams;
    c.tsi = 1; m.tsi = 2;
    add(t.announce, a, t.annSource, "224.0.23.14", 3937);
    add(t.configFiles, c, t.cfgSource, t.cfgGroup, t.cfgPort);
    add(t.mediaFiles, m, t.mediaSource, t.mediaGroup, t.mediaPort);
    return out;
}

dvbs::DvbsSignalConfig nipSignalConfig(GseKind kind, double sampleRate, double snrDb) {
    dvbs::DvbsSignalConfig c;
    c.tx.standard = 2; c.tx.mod = dvbs::kQpsk; c.tx.rate = 5; c.tx.symbolRate = 2e6; c.tx.hem = kind == GseKind::Hem;
    c.sampleRate = sampleRate;
    c.snrDb = snrDb;
    return c;
}

} // namespace dvbnip
} // namespace dect2
