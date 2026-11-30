// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Horus Binary v3: the reference record from horusdemodlib's horusbinaryv3/tests (every field of the schema, 162 bytes, from asn1tools on the upstream HorusBinaryV3.asn1) decodes
// exactly; a frame built here equals the bytes the reference ASN.1 tool (asn1tools, UPER) makes from the same fields; CRC and
// length handling; v1 and v2 frames still decode through parseFrame.
#include "dect2/horus/horus_v3.h"
#include "../common/test_util.h"
#include <cstdlib>
#include <cstring>
#include <string>
using namespace dect2::horus;

static std::vector<uint8_t> hex(const std::string& h) {
    std::vector<uint8_t> v;
    for (size_t i = 0; i + 1 < h.size(); i += 2) v.push_back((uint8_t)strtoul(h.substr(i, 2).c_str(), nullptr, 16));
    return v;
}
static std::string field(const Packet& p, const char* name) {
    for (const auto& c : p.custom) if (c.first == name) return c.second;
    return "<none>";
}

int main() {
    const auto ref = hex("7fee9a7a0f4110020c41669e803fffea30312a88000000031ce3e6918a9220c52462a488314918a9220ca0202020594d71708217ff41b20449142654b142a58b860e2040712adeae58d5a2c7ab98b61301903f2e48e8a71de61300020460cf0fbab73a1301903f2e48e8a71de61300020460cf0fbab73a7ffffff84f6f7011f9c047ec9e0007ffe0007fff804040590080fa0089c400c061a800c3d09000c3d09018");
    CHECK(ref.size() == 162, "reference record length");
    Packet p;
    CHECK(decodeV3Uper(ref.data(), (int)ref.size(), p), "reference record decodes");
    CHECK(p.kind == 3 && p.callsign == "abcDEF-0123abc-" && p.seq == 65535, "callsign and sequence");
    CHECK(p.lat == 90.0 && p.lon == -180.0 && p.altM == 50000, "position and altitude");
    CHECK(p.speedKmh == 255 && p.sats == 31 && p.tempC == -13 && std::abs(p.battV) < 1e-9, "speed, sats, internal temperature, battery");
    CHECK(field(p, "ascent_rate") == "327.67" && field(p, "pressure_hPa") == "127" && field(p, "humidity") == "100", "ascent, pressure, humidity: %s %s", field(p, "ascent_rate").c_str(), field(p, "pressure_hPa").c_str());
    CHECK(field(p, "temp_external") == "12.7" && field(p, "temp_custom1") == "-12.7" && field(p, "temp_custom2") == "12.7", "temperatures");
    CHECK(field(p, "solar_mV") == "16383" && field(p, "custom1_mV") == "0" && field(p, "custom2_mV") == "16383", "voltages");
    CHECK(field(p, "counts") == "1 100 1000 10000 100000 1000000 1000000", "counts");
    CHECK(field(p, "gnss_power_save") == "tracking", "power save state");
    CHECK(p.hour == 24 || p.hour == 0, "time of day 86400 is accepted");
    CHECK(field(p, "hbk8359hbk8359hbk835") == "1 2" && field(p, "crm114") == "11111111", "named sensors");
    CHECK(field(p, "extra3") == "ABCEDFGEFGH123324asdbkjbsdg", "string sensor: %s", field(p, "extra3").c_str());
    CHECK(field(p, "extra4") == "0.1234 1.232342345e+15 0.1234 1.232342345e+15", "real sensor: %s", field(p, "extra4").c_str());

    // the frame of the example flight packet: the UPER bytes the reference tool makes from the same fields
    Packet q;
    q.kind = 3; q.callsign = "VK3FUR"; q.seq = 1234; q.hour = 12; q.minute = 34; q.second = 56;
    q.lat = -34.8; q.lon = 138.5; q.altM = 23000; q.speedKmh = 50; q.sats = 12; q.tempC = -12; q.battV = 2.85;
    const auto u = encodeV3Uper(q);
    CHECK(u == hex("328585615181d04d25878950ea01e5fe105dc00c990e1e0b22"), "encoder equals the reference tool's bytes");
    for (int n : kV3Sizes) {
        if (n == 32) { q.callsign = "VK3FUR"; }
        const auto f = buildV3(q, n);
        Packet r;
        CHECK((int)f.size() == n && parseFrame(f.data(), n, Tables(), r), "frame of %d bytes parses", n);
        CHECK(r.kind == 3 && r.callsign == "VK3FUR" && r.seq == 1234 && r.hour == 12 && r.minute == 34 && r.second == 56 && r.sats == 12 && r.speedKmh == 50 && r.tempC == -12 && std::abs(r.battV - 2.85) < 1e-9, "frame of %d bytes fields", n);
        CHECK(std::abs(r.lat + 34.8) < 1e-9 && std::abs(r.lon - 138.5) < 1e-9 && r.altM == 23000, "frame of %d bytes position", n);
        auto bad = f; bad[10] ^= 1;
        CHECK(!parseFrame(bad.data(), n, Tables(), r), "a flipped bit fails the CRC (%d bytes)", n);
    }
    CHECK(buildV3(q, 20).empty(), "a record that does not fit is refused");
    CHECK(!parseV3(ref.data(), 128, p), "a record without a CRC is not a frame");

    // customData, via and an unknown time of day (-1), asn1tools output for the upstream schema
    const auto r2 = hex("8010980000000089544044aa200000021b595bdddb595bddc0404800");
    Packet p2;
    CHECK(decodeV3Uper(r2.data(), (int)r2.size(), p2) && p2.callsign == "a" && p2.altM == -1000 && p2.hour == 0 && field(p2, "custom_data") == "6D656F776D656F77" && field(p2, "via") == "1", "customData and via decode");

    // v1 and v2 still decode
    Tables t;
    const auto v2 = hex("00015F000C223800000000000000000000000000000152069E3FC87BD20429BE");
    CHECK(parseFrame(v2.data(), 32, t, p) && p.kind == 2 && p.seq == 95, "v2 frame still decodes");
    Packet a; a.kind = 1; a.payloadId = 7; a.seq = 5; a.lat = 54.9; a.lon = 23.9; a.altM = 1000; a.speedKmh = 3; a.sats = 8; a.tempC = 10; a.battV = 3.0;
    const auto v1 = buildBinary(a, 1);
    CHECK(v1.size() == 22 && parseFrame(v1.data(), 22, t, p) && p.kind == 1 && p.seq == 5, "v1 frame still decodes");
    return testSummary("test_horus_v3");
}
