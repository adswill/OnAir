// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// RadioReference import: validation, SOAP request and answer parsing (answers written by hand from the soap2 WSDL), faults, UK CSV, and the whole
// fetch through a fake transport (no network).
#include "dect2/channels/radioreference.h"
#include <cstdio>

using namespace dect2;
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: " __VA_ARGS__); printf("\n"); fails++; } } while (0)

static std::string wrap(const std::string& ret) {
    return "<?xml version=\"1.0\" encoding=\"ISO-8859-1\"?><SOAP-ENV:Envelope xmlns:SOAP-ENV=\"http://schemas.xmlsoap.org/soap/envelope/\" xmlns:ns1=\"http://api.radioreference.com/soap2\">"
           "<SOAP-ENV:Body><ns1:Response>" + ret + "</ns1:Response></SOAP-ENV:Body></SOAP-ENV:Envelope>";
}
static const char* kZip = "<return><zipCode>90210</zipCode><lat>34.09</lat><lon>-118.41</lon><city>Beverly Hills</city><stid>6</stid><ctid>201</ctid></return>";
static const char* kCounty = "<return><ctid>201</ctid><countyName>Los Angeles</countyName><cats><item><cid>1</cid><cName>Fire Dispatch</cName><subcats>"
    "<item><scid>11</scid><scName>Main</scName></item><item><scid>12</scid><scName>Tactical</scName></item></subcats></item></cats></return>";
static const char* kFreqs = "<return><item><fid>1</fid><out>154.2500</out><in>0</in><descr>Dispatch &amp; Alerting</descr><alpha>FD Disp</alpha><tone>100.0 PL</tone><mode>FM</mode></item>"
    "<item><fid>2</fid><out>121.5</out><descr>Guard</descr><alpha></alpha><tone></tone><mode>AM</mode></item>"
    "<item><fid>3</fid><out>0</out><descr>bad</descr><mode>FM</mode></item></return>";
static const char* kFault = "<SOAP-ENV:Fault><faultcode>SOAP-ENV:Client</faultcode><faultstring>Invalid username or password</faultstring></SOAP-ENV:Fault>";

int main() {
    std::string n;
    CHECK(rrValidateUsZip("90210", n) && n == "90210", "zip");
    CHECK(rrValidateUsZip(" 90210-1234 ", n) && n == "90210", "zip+4");
    CHECK(!rrValidateUsZip("9021", n) && !rrValidateUsZip("9021a", n) && !rrValidateUsZip("00000", n) && !rrValidateUsZip("90210-12", n), "bad zips");
    CHECK(rrValidateUkPostcode("sw1a1aa", n) && n == "SW1A 1AA", "postcode %s", n.c_str());
    CHECK(rrValidateUkPostcode("M1 1AE", n) && n == "M1 1AE", "short postcode");
    CHECK(rrValidateUkPostcode("EC1A 1BB", n) && n == "EC1A 1BB", "EC1A");
    CHECK(!rrValidateUkPostcode("12345", n) && !rrValidateUkPostcode("SW1A", n) && !rrValidateUkPostcode("SW1A 1A1", n) && !rrValidateUkPostcode("", n), "bad postcodes");

    RrCredentials c{"u<s>", "p&w", "KEY"};
    const std::string env = rrEnvelope("getZipcodeInfo", {{"zipcode", "xsd:int", "90210"}}, c);
    CHECK(env.find("u&lt;s&gt;") != std::string::npos && env.find("p&amp;w") != std::string::npos, "credentials escaped");
    CHECK(env.find("<zipcode xsi:type=\"xsd:int\">90210</zipcode>") != std::string::npos && env.find("<appKey xsi:type=\"xsd:string\">KEY</appKey>") != std::string::npos, "envelope");
    CHECK(rrSoapAction("getZipcodeInfo") == "http://api.radioreference.com/soap2#getZipcodeInfo", "action");

    RrZip z; RrError e;
    CHECK(rrParseZipInfo(wrap(kZip), z, e) && z.ctid == 201 && z.stid == 6 && z.city == "Beverly Hills", "zip info");
    CHECK(!rrParseZipInfo(wrap("<return></return>"), z, e) && e.kind == RrError::Other, "unknown zip");
    CHECK(!rrParseZipInfo(wrap(kFault), z, e) && e.kind == RrError::BadCredentials, "fault: credentials");
    CHECK(rrFault(wrap("<SOAP-ENV:Fault><faultstring>Premium subscription required</faultstring></SOAP-ENV:Fault>")).kind == RrError::NoSubscription, "fault: subscription");
    CHECK(rrFault("not xml <<").kind == RrError::Other, "garbage");

    std::vector<RrSubcat> subs;
    CHECK(rrParseCountyInfo(wrap(kCounty), subs, e) && subs.size() == 2 && subs[1].scid == 12 && subs[0].category == "Fire Dispatch" && subs[1].name == "Tactical", "county info");

    std::vector<Memory> v;
    CHECK(rrParseFreqs(wrap(kFreqs), "Fire / Main", v, e) && v.size() == 2, "freqs %zu", v.size());
    if (v.size() == 2) {
        CHECK(v[0].freqHz == 154250000 && v[0].name == "FD Disp" && v[0].options["tone"] == "100.0 PL" && v[0].options["demod"] == "nfm" && v[0].group == "Fire / Main" && v[0].notes == "Dispatch & Alerting", "freq 0");
        CHECK(v[1].freqHz == 121500000 && v[1].name == "Guard" && v[1].options["demod"] == "am" && !v[1].options.count("tone"), "freq 1");
    }

    // UK / site CSV
    MemoryLoadReport rep;
    const std::string csv = "Frequency,Description,Mode,Tone,Category\n446.00625,\"PMR446, channel 1\",NFM,,Licence free\n462.5625,,,,\nbad,row,FM,,\n";
    auto m = rrParseCsv(csv, "RR UK", rep);
    CHECK(m.size() == 2 && rep.skipped == 1, "uk csv %zu %zu", m.size(), rep.skipped);
    if (m.size() == 2) CHECK(m[0].freqHz == 446006250 && m[0].name == "PMR446, channel 1" && m[0].group == "Licence free" && m[1].group == "RR UK", "uk csv rows");
    MemoryLoadReport r2;
    CHECK(rrParseCsv("a,b\n1,2\n", "", r2).empty() && !r2.ok, "no frequency column");

    // whole fetch, fake transport
    int calls = 0;
    RrTransport fake = [&](const std::string& url, const std::string& act, const std::string&) {
        calls++;
        RrTransportReply r; r.status = 200;
        CHECK(url.compare(0, 8, "https://") == 0, "https only");
        if (act.find("getZipcodeInfo") != std::string::npos) r.body = wrap(kZip);
        else if (act.find("getCountyInfo") != std::string::npos) r.body = wrap(kCounty);
        else r.body = wrap(kFreqs);
        return r;
    };
    std::vector<Memory> all;
    CHECK(rrFetchUsZip(fake, c, "90210", all, e) && calls == 4 && all.size() == 4, "fetch %d calls %zu", calls, all.size());
    all.clear(); calls = 0;
    CHECK(!rrFetchUsZip(fake, c, "nope", all, e) && calls == 0, "bad zip makes no call");
    CHECK(!rrFetchUsZip(fake, RrCredentials{"u", "", "k"}, "90210", all, e) && e.kind == RrError::BadCredentials && calls == 0, "missing key");
    RrTransport down = [](const std::string&, const std::string&, const std::string&) { return RrTransportReply(); };
    CHECK(!rrFetchUsZip(down, c, "90210", all, e) && e.text.find("No connection") != std::string::npos, "no network");
    RrTransport bad = [](const std::string&, const std::string&, const std::string&) { RrTransportReply r; r.status = 200; r.body = wrap(kFault); return r; };
    CHECK(!rrFetchUsZip(bad, c, "90210", all, e) && e.kind == RrError::BadCredentials, "fault through fetch");

    printf(fails ? "radioreference: %d FAILED\n" : "radioreference: all passed\n", fails);
    return fails ? 1 : 0;
}
