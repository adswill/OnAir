// DVB-NIP (ETSI TS 103 876) without the radio: RFC 5052 block partitioning, MD5, the FDT of the standard's example, FLUTE objects through every
// parameter combination (symbol length, block size, 16 and 48 bit TOI, with and without EXT_FTI), files before the FDT, packets lost and repeated,
// damaged files, the documents (NIF, SIF, service list, gateway configuration) written and read back, and the receiver's IP path with a
// changing announcement source.
#include "dect2/dvbnip/dvbnip_flute.h"
#include "dect2/dvbnip/dvbnip_gen.h"
#include "dect2/dvbnip/dvbnip_rx.h"
#include "dect2/dvbs/dvbs_ip.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <random>
using namespace dect2;
using namespace dect2::dvbnip;
#include "../common/test_util.h"

static std::vector<uint8_t> blob(size_t n, uint32_t seed) {
    std::vector<uint8_t> v(n);
    uint32_t s = seed * 2654435761u + 7;
    for (auto& b : v) { s = s * 1664525u + 1013904223u; b = (uint8_t)(s >> 24); }
    return v;
}

static void planTests() {
    BlockPlan p;
    CHECK(planBlocks(100000, 50, 1000, p) && p.T == 100 && p.N == 2 && p.large == 50 && p.small == 50 && p.nLarge == 0, "100 symbols in two blocks of 50");
    CHECK(planBlocks(6500, 3, 1000, p) && p.T == 7 && p.N == 3 && p.large == 3 && p.small == 2 && p.nLarge == 1, "7 symbols, B 3: blocks of 3, 2, 2");
    CHECK(p.symbols(0) == 3 && p.symbols(1) == 2 && p.symbols(2) == 2 && p.firstSymbol(0) == 0 && p.firstSymbol(1) == 3 && p.firstSymbol(2) == 5 && p.firstSymbol(3) == 7, "block starts");
    CHECK(planBlocks(1, 5500, 1380, p) && p.T == 1 && p.N == 1, "one byte");
    CHECK(!planBlocks(0, 5500, 1380, p) && !planBlocks(10, 0, 1380, p) && !planBlocks(10, 5500, 0, p), "degenerate inputs refused");
    CHECK(!planBlocks(1000000000ull, 1, 1, p), "more than 65536 blocks refused");
    CHECK(md5Base64(nullptr, 0) == "1B2M2Y8AsgTpgAmY7PhCfg==", "MD5 of nothing: %s", md5Base64(nullptr, 0).c_str());
    CHECK(md5Base64((const uint8_t*)"abc", 3) == "kAFQmDzST7DWlj99KOF/cg==", "MD5 of abc");
    std::vector<uint8_t> a(100, 'a');
    CHECK(md5Base64(a.data(), a.size()) == "NqksyUqeD6IfYl+L+wB63w==", "MD5 of 100 bytes (two blocks)");
}

static void fdtTests() {
    const char* x =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<FDT-Instance xmlns=\"urn:IETF:metadata:2005:FLUTE:FDT\" xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\"\n"
        "xmlns:sv=\"urn:3gpp:metadata:2009:MBMS:schemaVersion\" Expires=\"3911896521\"\nFEC-OTI-FEC-Encoding-ID=\"0\" FEC-OTI-FEC-Instance-ID=\"0\"\n"
        "FEC-OTI-Maximum-Source-Block-Length=\"5500\" FEC-OTI-Encoding-Symbol-Length=\"1380\"\nFEC-OTI-Max-Number-of-Encoding-Symbols=\"5500\">\n"
        "<File\nContent-Location=\"urn:dvb:metadata:cs:NativeIPMulticastTransportObjectTypeCS:2023:bootstrap\"\nTOI=\"1\" Content-Length=\"3619\" Transfer-Length=\"3619\"\n"
        "Content-Type=\"application/xml+dvb-mabr-session-configuration\" Content-Encoding=\"null\"\nContent-MD5=\"RSp42jQNEiCzyVwv1s+ocw==\" FEC-OTI-FEC-Encoding-ID=\"0\"\n"
        "FEC-OTI-FEC-Instance-ID=\"0\" FEC-OTI-Maximum-Source-Block-Length=\"5500\"\nFEC-OTI-Encoding-Symbol-Length=\"1380\" FEC-OTI-Max-Number-of-Encoding-Symbols=\"5500\">\n"
        "<sv:delimiter>0</sv:delimiter>\n<sv:delimiter>0</sv:delimiter>\n</File>\n"
        "<File Content-Location=\"http://dvb.gw/ses.com/dvbi/service_list_entry_point.xml\" TOI=\"5\"\nContent-Length=\"2571\" Transfer-Length=\"2571\" Content-Type=\"application/xml+dvb-i-slep\"\n"
        "Content-Encoding=\"null\">\n<sv:delimiter>0</sv:delimiter>\n</File>\n<sv:schemaVersion>4</sv:schemaVersion>\n</FDT-Instance>\n";
    Fdt f;
    CHECK(parseFdt(x, f) && f.files.size() == 2, "the example FDT parses");
    if (f.files.size() == 2) {
        CHECK(f.files[0].toi == 1 && f.files[0].transferLength == 3619 && f.files[0].E == 1380 && f.files[0].B == 5500 && f.files[0].type == kTypeGatewayConfig, "first file");
        CHECK(f.files[0].md5 == "RSp42jQNEiCzyVwv1s+ocw==" && f.files[0].fecId == 0, "its digest");
        CHECK(f.files[1].toi == 5 && f.files[1].E == 1380 && f.files[1].B == 5500, "the second file takes the FDT defaults");
    }
    CHECK(!parseFdt("<Other/>", f) && !parseFdt("not xml", f), "not an FDT");
}

// the objects of one sender through a receiver
static bool deliverAll(const std::vector<std::vector<uint8_t>>& packets, FluteReceiver& rx) { bool ok = true; for (auto& p : packets) ok = rx.push(p.data(), p.size()) && ok; return ok; }

static void paramTests() {
    int combos = 0;
    for (uint32_t E : {64u, 256u, 1000u, 1380u})
        for (uint32_t B : {1u, 3u, 64u, 5500u})
            for (int toiBits : {16, 48})
                for (bool fti : {true, false})
                    for (size_t size : {(size_t)1, (size_t)E - 1, (size_t)E, (size_t)E + 1, (size_t)5000, (size_t)30011}) {
                        AlcParams p;
                        p.E = E; p.B = B; p.toiBits = toiBits; p.fti = fti; p.tsi = 0;
                        FluteSender s(p);
                        AlcFile f; f.location = "urn:test:a"; f.type = "application/xml"; f.toi = toiBits == 48 ? 0x0000123456789AULL : 7; f.data = blob(size, (uint32_t)(E + B + size));
                        s.add(f);
                        AlcFile g; g.location = "urn:test:b"; g.type = "video/mp4"; g.toi = f.toi + 1; g.data = blob(size / 2 + 3, 5);
                        s.add(g);
                        FluteReceiver rx(0);
                        std::map<std::string, std::vector<uint8_t>> got;
                        rx.onFile = [&](const FluteFileInfo& i, const std::vector<uint8_t>& d) { got[i.location] = d; };
                        const bool first = (combos++ % 2) == 0;
                        CHECK(deliverAll(s.cycle(first), rx), "E %u B %u: every packet is ALC", E, B);
                        std::vector<uint8_t> x;
                        CHECK(got.count("urn:test:a") && got["urn:test:a"] == f.data && got.count("urn:test:b") && got["urn:test:b"] == g.data,
                              "E %u B %u TOI %d fti %d size %zu fdtFirst %d: files %zu recovered", E, B, toiBits, fti, size, first, got.size());
                        CHECK(rx.fileData("urn:test:a", x) && x == f.data, "fileData by location");
                    }
    printf("  %d parameter combinations\n", combos);
}

static void lossTests() {
    // a file spread over many blocks, 35 % of the packets lost in every cycle, FDT lost sometimes: the carousel completes it
    AlcParams p; p.E = 700; p.B = 11;
    FluteSender s(p);
    AlcFile f; f.location = "urn:test:big"; f.type = "video/mp4"; f.toi = 3; f.data = blob(90001, 3);
    s.add(f);
    std::mt19937 rng(5);
    FluteReceiver rx(0);
    bool have = false;
    rx.onFile = [&](const FluteFileInfo&, const std::vector<uint8_t>& d) { have = d == f.data; };
    int cycles = 0;
    while (!have && cycles < 60) {
        for (auto& pk : s.cycle(cycles % 2 == 0)) {
            if (rng() % 100 < 35) continue;
            rx.push(pk.data(), pk.size());
            if (rng() % 10 == 0) rx.push(pk.data(), pk.size());   // a repeat
        }
        cycles++;
    }
    printf("  35 %% loss: complete after %d cycles, %llu duplicates\n", cycles, (unsigned long long)rx.stats().duplicates);
    CHECK(have, "the file arrives byte for byte through 35 %% loss");
    CHECK(rx.stats().duplicates > 0, "repeats are counted");

    // files first, FDT only in the last packets
    FluteReceiver r2(0);
    int n = 0;
    r2.onFile = [&](const FluteFileInfo&, const std::vector<uint8_t>& d) { n += d == f.data; };
    AlcParams q = p; q.fti = false;   // no EXT_FTI: the sizes are not known until the FDT
    FluteSender s2(q); s2.add(f);
    auto pk = s2.cycle(false);
    for (size_t i = 0; i + 1 < pk.size(); i++) { r2.push(pk[i].data(), pk[i].size()); }
    CHECK(n == 0, "nothing yet without the FDT");
    // the FDT is in the last packets of the cycle: find where it starts (TOI 0)
    FluteReceiver r3(0);
    n = 0;
    r3.onFile = [&](const FluteFileInfo&, const std::vector<uint8_t>& d) { n += d == f.data; };
    for (auto& x : pk) r3.push(x.data(), x.size());
    CHECK(n == 1, "FDT after the data, no EXT_FTI: the file completes when the FDT arrives (%d)", n);
}

static void damageTests() {
    AlcParams p; p.E = 500; p.B = 20;
    FluteSender s(p);
    AlcFile f; f.location = "urn:test:x"; f.type = "video/mp4"; f.toi = 9; f.data = blob(4000, 9);
    s.add(f);
    FluteReceiver rx(0);
    int n = 0;
    rx.onFile = [&](const FluteFileInfo&, const std::vector<uint8_t>& d) { n += d == f.data; };
    auto pk = s.cycle();
    // one byte of one data packet changed: the MD5 of the FDT catches it, the next cycle repairs it
    auto bad = pk;
    bad[bad.size() / 2 + 1].back() ^= 0x55;
    for (auto& x : bad) rx.push(x.data(), x.size());
    CHECK(n == 0 && rx.stats().md5Bad == 1, "a damaged file is refused (md5Bad %llu)", (unsigned long long)rx.stats().md5Bad);
    for (auto& x : pk) rx.push(x.data(), x.size());
    CHECK(n == 1, "the next cycle delivers it");

    // junk: random bytes, truncated headers, wrong sizes: nothing crashes and nothing is delivered
    FluteReceiver j(0);
    int m = 0;
    j.onFile = [&](const FluteFileInfo&, const std::vector<uint8_t>&) { m++; };
    std::mt19937 rng(1);
    for (int i = 0; i < 3000; i++) {
        std::vector<uint8_t> v(rng() % 200);
        for (auto& b : v) b = (uint8_t)rng();
        if (!v.empty() && i % 2) v[0] = 0x10;
        j.push(v.data(), v.size());
    }
    for (size_t cut : {0u, 1u, 7u, 11u, 15u, 20u}) { auto c = pk[2]; c.resize(std::min<size_t>(cut, c.size())); j.push(c.data(), c.size()); }
    CHECK(m == 0, "junk delivers no file");

    // a packet of another TSI is ignored by a receiver bound to TSI 0
    AlcParams other = p; other.tsi = 5;
    FluteSender so(other); so.add(f);
    FluteReceiver r0(0);
    int k = 0;
    r0.onFile = [&](const FluteFileInfo&, const std::vector<uint8_t>&) { k++; };
    for (auto& x : so.cycle()) r0.push(x.data(), x.size());
    CHECK(k == 0 && r0.stats().ignored > 0, "another TSI is ignored");
    FluteReceiver rAny(-1);
    for (auto& x : so.cycle()) rAny.push(x.data(), x.size());
    CHECK(rAny.stats().filesComplete == 1, "any TSI accepted when none is set");

    // an FEC scheme other than 0 is reported, not decoded
    AlcParams fp = p; fp.fecId = 1;
    FluteSender sf(fp); sf.add(f);
    FluteReceiver rf(0);
    for (auto& x : sf.cycle()) rf.push(x.data(), x.size());
    CHECK(rf.stats().unsupportedFec == 1 && rf.stats().filesComplete == 0, "unsupported FEC id counted: %llu", (unsigned long long)rf.stats().unsupportedFec);
    bool flagged = false;
    for (auto& i : rf.files()) flagged = flagged || i.unsupportedFec;
    CHECK(flagged, "and flagged on the file");
}

static void documentTests() {
    const NipTestStream t = makeTestStream();
    Nif n;
    CHECK(parseNif(buildNif(t.nif), n), "NIF parses");
    CHECK(n.networks.size() == 2 && n.networks[0].actual && !n.networks[1].actual && n.networks[0].name == "TestSat" && n.networks[0].networkId == 1, "networks");
    CHECK(n.networks[0].hasPosition && n.networks[0].orbitalPosition == 19.2 && n.networks[1].orbitalPosition == -13.0, "orbital positions, west negative");
    CHECK(n.networks[0].streams.size() == 2 && n.networks[0].streams[0].s2x && n.networks[0].streams[0].frequencyKHz == 1152300 && n.networks[0].streams[0].symbolRateKs == 22000 &&
          n.networks[0].streams[0].rollOff == 0.25 && n.networks[0].streams[0].linkLayer == "GSE-Lite" && n.networks[0].streams[0].isi == 0, "S2X stream");
    CHECK(n.networks[0].streams[1].bootstrap && n.networks[0].streams[1].modulation == "8PSK" && n.networks[0].streams[1].fec == "5/6" && n.networks[0].streams[1].carrierId == 1028 &&
          n.networks[0].streams[1].serviceId == 100 && n.networks[0].streams[1].bootstrapStatus == "Active", "bootstrap S2 stream");
    CHECK(n.version == t.nif.version && n.type == "Physical Network", "version and type");
    // the standard's own NIF example (clause 8.4.2.2.7), with its stray blank in a closing tag
    const char* ex =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<NetworkInformationFile xmlns:tva=\"urn:tva:metadata:2019\" xmlns=\"urn:dvb:metadata:nativeip:2023\">\n"
        "<VersionUpdate>2021-12-20T23:00:00Z</VersionUpdate>\n<NIFType>Physical Network</NIFType>\n<ActualBroadcastNetwork>\n<NetworkType>Satellite</NetworkType>\n<NetworkName>SES</NetworkName>\n"
        "<SatellitePosition>\n<OrbitalPosition>019.2</OrbitalPosition>\n<West_East_flag>East</West_East_flag>\n</SatellitePosition>\n<NIPNetworkID>1</NIPNetworkID>\n<NIPStream>\n"
        "<LinkLayerFormat>GSE-Lite</LinkLayerFormat>\n<NIPCarrierID>1021</NIPCarrierID>\n<NIPLinkID>0</NIPLinkID>\n<NIPServiceID>0</NIPServiceID>\n<DVBS2X_NIPDeliveryParameters>\n"
        "<receiver_profiles>Broadcast services</receiver_profiles>\n<S2X_mode>S2X</S2X_mode>\n<Frequency>1152300</Frequency>\n<Polarization>horizontal</Polarization>\n<Roll_off>0.25</Roll_off>\n"
        "<SymbolRate>22000</SymbolRate>\n<input_stream_identifier>0</input_stream_identifier >\n</DVBS2X_NIPDeliveryParameters>\n</NIPStream>\n</ActualBroadcastNetwork>\n</NetworkInformationFile>\n";
    CHECK(parseNif(ex, n) && n.networks.size() == 1 && n.networks[0].streams.size() == 1 && n.networks[0].streams[0].isi == 0 && n.networks[0].streams[0].symbolRateKs == 22000 &&
          n.networks[0].orbitalPosition == 19.2, "the example of the standard");

    Sif s;
    CHECK(parseSif(buildSif(t.sif), s) && s.streams.size() == 1 && s.streams[0].uris == t.sif.streams[0].uris && s.streams[0].carrierId == 1021 &&
          s.streams[0].applications.size() == 1 && s.providerName == "OnAir Test", "SIF");
    DvbiServiceList l;
    CHECK(parseServiceList(buildServiceList(t.list), l) && l.services.size() == 2 && l.name == "Test FTA" && l.services[0].uniqueId == "tag:test.example,2024:svc1" &&
          l.services[0].uri == "https://dvb.gw/test.example/one.mpd" && l.services[1].name == "Test Two" && l.services[0].sourceType == "urn:dvb:metadata:source:dvb-dash" &&
          l.services[0].serviceType.find("linear") != std::string::npos, "service list");
    GatewayConfig g;
    CHECK(parseGatewayConfig(buildGatewayConfig(t.config), g) && g.sessions.size() == 2 && g.sessions[0].gatewayConfig && !g.sessions[1].gatewayConfig && g.sessions[0].protocol == "FLUTE" &&
          g.sessions[1].group == "232.98.2.1" && g.sessions[1].port == 10000 && g.sessions[1].tsi == 2 && g.sessions[1].maxBitrate == 3000000 && g.sessions[0].source == "10.20.0.2", "gateway configuration");
    // the standard's bootstrap example (clause 8.5.2.2): FLUTE, TSI written with the standard's spelling
    const char* gx =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<MulticastGatewayConfiguration xmlns=\"urn:dvb:metadata:MulticastSessionConfiguration:2019\" validityPeriod=\"P1D\">\n"
        "<MulticastGatewayConfigurationTransportSession transportSecurity=\"integrityAndAuthenticity\">\n<TransportProtocol protocolIdentifier=\"urn:dvb:metadata:cs:MulticastTransportProtocolCS:2019:FLUTE\" protocolVersion=\"1\"/>\n"
        "<EndpointAddress>\n<NetworkSourceAddress>10.1.100.1</NetworkSourceAddress>\n<NetworkDestinationGroupAddress>232.98.1.1</NetworkDestinationGroupAddress>\n"
        "<TransportDestinationPort>9999</TransportDestinationPort>\n<MediaTransportSessionIdentfier>1</MediaTransportSessionIdentfier>\n</EndpointAddress>\n<BitRate maximum=\"200000\"/>\n"
        "</MulticastGatewayConfigurationTransportSession>\n</MulticastGatewayConfiguration>\n";
    CHECK(parseGatewayConfig(gx, g) && g.sessions.size() == 1 && g.sessions[0].group == "232.98.1.1" && g.sessions[0].port == 9999 && g.sessions[0].tsi == 1 && g.sessions[0].maxBitrate == 200000 &&
          g.sessions[0].gatewayConfig, "the bootstrap example of the standard");
    CHECK(documentKind(buildNif(t.nif)) == "nif" && documentKind(buildSif(t.sif)) == "sif" && documentKind(buildServiceList(t.list)) == "servicelist" &&
          documentKind(gx) == "gateway" && documentKind("<a/>") == "" && documentKind("junk") == "", "document kinds");
    CHECK(!parseNif("<ServiceList/>", n) && !parseSif("", s) && !parseServiceList("<x/>", l) && !parseGatewayConfig("<x/>", g), "wrong documents refused");
}

// the receiver's IP path: three sessions, the gateway configuration unlocks the sessions it names, the source address of the announcement channel
static void receiverTests() {
    const NipTestStream t = makeTestStream();
    AlcParams ap, op;
    ap.E = op.E = 1380;
    const auto d = carouselDatagrams(t, ap, op);
    std::mt19937 rng(3);
    auto feed = [&](DvbNipReceiver& rx, const std::vector<NipDatagram>& dg, int drop) {
        for (const NipDatagram& x : dg) {
            if (drop && (int)(rng() % 100) < drop) continue;
            uint8_t s[4], dd[4];
            unsigned a, b, c, e;
            sscanf(x.src.c_str(), "%u.%u.%u.%u", &a, &b, &c, &e); s[0] = (uint8_t)a; s[1] = (uint8_t)b; s[2] = (uint8_t)c; s[3] = (uint8_t)e;
            sscanf(x.dst.c_str(), "%u.%u.%u.%u", &a, &b, &c, &e); dd[0] = (uint8_t)a; dd[1] = (uint8_t)b; dd[2] = (uint8_t)c; dd[3] = (uint8_t)e;
            auto ip = dvbsip::buildUdpV4(s, dd, x.sport, x.dport, x.payload, true);
            rx.feedIp(ip.data(), ip.size());
        }
    };
    for (int drop : {0, 25}) {
        DvbNipReceiver rx;
        std::vector<std::string> done;
        rx.setFileCallback([&](const std::string& s, const FluteFileInfo& i, const std::vector<uint8_t>&) { done.push_back(s + "|" + i.location); });
        for (int cycle = 0; cycle < 12; cycle++) feed(rx, d, drop);
        DvbNipTelemetry tel;
        CHECK(rx.telemetry(tel, 0), "telemetry");
        CHECK(tel.announcement && tel.announceSource == "10.20.0.1", "announcement channel found at %s", tel.announceSource.c_str());
        CHECK(tel.haveNif && tel.haveSif && tel.haveGateway && tel.nif.networks.size() == 2 && tel.serviceLists.size() == 1 && tel.serviceCount == 2, "documents: nif %d sif %d gw %d services %zu", tel.haveNif, tel.haveSif, tel.haveGateway, tel.serviceCount);
        CHECK(tel.gateway.sessions.size() == 2, "gateway sessions %zu (bootstrap and the media session from the configuration file)", tel.gateway.sessions.size());
        CHECK(tel.sessions.size() == 3 && tel.sessions[0].announcement, "three sessions, announcement first: %zu", tel.sessions.size());
        size_t complete = 0;
        for (auto& f : tel.files) complete += f.complete;
        CHECK(complete == 8, "8 files complete (drop %d%%): %zu", drop, complete);
        for (const auto* v : {&t.announce, &t.configFiles, &t.mediaFiles})
            for (const AlcFile& f : *v) { std::vector<uint8_t> x; CHECK(rx.fileData(f.location, x) && x == f.data, "file %s byte-exact (drop %d%%)", f.location.c_str(), drop); }
        bool kinds = false;
        for (auto& f : tel.files) if (f.location.find("one.mpd") != std::string::npos) kinds = f.kind == "mpd";
        CHECK(kinds, "the manifest is told apart");
        CHECK(tel.dataValid, "data valid");
        // the seq moves
        DvbNipTelemetry t2;
        CHECK(!rx.telemetry(t2, tel.seq) , "nothing new since the last report");
        feed(rx, d, 0);
        CHECK(rx.telemetry(t2, tel.seq) && t2.seq > tel.seq, "new datagrams move seq");
        // another source on the announcement channel: another NIP stream, the documents are forgotten
        auto d2 = d;
        for (auto& x : d2) if (x.dst == "224.0.23.14") x.src = "10.20.0.77";
        std::vector<NipDatagram> annOnly;
        for (auto& x : d2) if (x.dst == "224.0.23.14") annOnly.push_back(x);
        feed(rx, annOnly, 0);
        DvbNipTelemetry t3;
        rx.telemetry(t3, 0);
        CHECK(t3.streamChanges == 1 && t3.announceSource == "10.20.0.77" && t3.haveNif, "stream change counted, the new stream's documents read: %llu", (unsigned long long)t3.streamChanges);
        CHECK(t3.sessions.size() == 1, "the old sessions are gone: %zu", t3.sessions.size());
        rx.reset();
        DvbNipTelemetry t4;
        rx.telemetry(t4, 0);
        CHECK(!t4.announcement && !t4.haveNif && t4.files.empty(), "reset forgets everything");
    }
}

int main() {
    planTests();
    fdtTests();
    paramTests();
    lossTests();
    damageTests();
    documentTests();
    receiverTests();
    return testSummary("dvbnip flute");
}
