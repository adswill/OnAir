// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// TETRA SDS text coding schemes (EN 300 392-2 table 29.29): the 7-bit GSM alphabet with its octet packing (clause 29.5.4.2, TS 100 900), ISO 8859-1,
// UCS-2 / UTF-16BE, and a scheme that is shown as hex. Each is a hand-built SDS (D-SDS-DATA, PID 0x02 or 0x09, reserved bit then the 7-bit scheme).
#include "dect2/tetra/tetra_sds.h"
#include "dect2/tetra/tetra_sdstext.h"
#include <string>
#include <vector>
using namespace dect2::tetra;
#include "../common/test_util.h"

namespace {
void putBits(Bits& b, uint64_t v, int n) { for (int i = n - 1; i >= 0; i--) b.push_back((uint8_t)((v >> i) & 1)); }

// GSM 7-bit packing by hand: septet k bit j is stream bit 7k + j, stream bit s sits in octet s / 8 at bit s % 8 (least significant first); octets are sent MSB first
Bits pack7(const std::vector<int>& septets) {
    const size_t nbits = septets.size() * 7;
    std::vector<uint8_t> oct((nbits + 7) / 8, 0);
    for (size_t k = 0; k < septets.size(); k++)
        for (int j = 0; j < 7; j++) { const size_t s = 7 * k + j; oct[s / 8] |= (uint8_t)(((septets[k] >> j) & 1) << (s % 8)); }
    Bits b;
    for (uint8_t o : oct) putBits(b, o, 8);
    return b;
}

// a D-SDS-DATA from `issi` with the text coding scheme `tcs` and the payload bits `payload`
Bits sdsWith(int pid, int tcs, const Bits& payload) {
    Bits ud;
    putBits(ud, (uint64_t)tcs & 0x7F, 8);   // reserved bit 0 then the 7-bit scheme
    ud.insert(ud.end(), payload.begin(), payload.end());
    return buildSdsData(2001234, ud, pid);
}

std::vector<int> gsmSeptets(const char* ascii) {   // only the characters used below
    std::vector<int> s;
    for (const char* p = ascii; *p; p++) s.push_back(*p == '@' ? 0x00 : *p);
    return s;
}
}  // namespace

int main() {
    // 7-bit: "hello" packs to E8 32 9B FD 06 (the standard's worked octets), decoded back
    {
        const Bits packed = pack7(gsmSeptets("hello"));
        const std::vector<uint8_t> expect = {0xE8, 0x32, 0x9B, 0xFD, 0x06};
        CHECK(packed.size() == 40, "7-bit packing length %zu", packed.size());
        for (size_t i = 0; i < expect.size() && i * 8 + 8 <= packed.size(); i++) {
            unsigned v = 0;
            for (int k = 0; k < 8; k++) v = v << 1 | packed[i * 8 + k];
            CHECK(v == expect[i], "7-bit octet %zu is %02X", i, v);
        }
        SdsMsg m;
        CHECK(parseSdsData(sdsWith(0x02, 0, packed), m) && m.kind == "text" && m.text == "hello", "7-bit hello, got '%s'", m.text.c_str());
        CHECK(m.callingIssi == 2001234, "issi");
    }
    // 7-bit: the same scheme on PID 0x09 (simple immediate text), a GSM escape to the extension table (EUR, brackets), A umlaut, and an @ at the end
    // dropped as octet padding
    {
        std::vector<int> s = {0x1B, 0x65};                         // escape + EUR sign
        s.push_back(0x1B); s.push_back(0x3C); s.push_back(0x41); s.push_back(0x1B); s.push_back(0x3E);   // [ A ]  ... the A is plain
        s.push_back(0x5B);                                         // A umlaut (GSM 0x5B)
        s.push_back(0x00);                                         // @ as trailing padding
        SdsMsg m;
        CHECK(parseSdsData(sdsWith(0x09, 0, pack7(s)), m) && m.kind == "text", "7-bit escape parsed");
        CHECK(m.text == "\xE2\x82\xAC[A]\xC3\x84", "7-bit extension and umlaut, got '%s'", m.text.c_str());
    }
    // ISO 8859-1 (the 8 bit scheme, value 1): "U" and e acute
    {
        Bits payload;
        putBits(payload, 0x55, 8); putBits(payload, 0xE9, 8);
        SdsMsg m;
        CHECK(parseSdsData(sdsWith(0x02, 1, payload), m) && m.kind == "text" && m.text == "U\xC3\xA9", "8859-1 gives UTF-8, got '%s'", m.text.c_str());
        SdsMsg t;
        CHECK(parseSdsData(buildSdsText(2001234, "Unit 7 on scene"), t) && t.text == "Unit 7 on scene", "buildSdsText round trip");
    }
    // UCS-2 / UTF-16BE (scheme 26): A, euro sign, a surrogate pair (U+1F600) gives one code point
    {
        Bits payload;
        putBits(payload, 0x0041, 16); putBits(payload, 0x20AC, 16); putBits(payload, 0xD83D, 16); putBits(payload, 0xDE00, 16);
        SdsMsg m;
        CHECK(parseSdsData(sdsWith(0x02, 26, payload), m) && m.kind == "text" && m.text == "A\xE2\x82\xAC\xF0\x9F\x98\x80", "UCS-2, got '%s'", m.text.c_str());
    }
    // a scheme not decoded here (8859-2, value 2): the bytes as hex
    {
        Bits payload;
        putBits(payload, 0x41, 8); putBits(payload, 0xB1, 8);
        SdsMsg m;
        CHECK(parseSdsData(sdsWith(0x02, 2, payload), m) && m.kind == "text" && m.text == "coding 2, hex 41 B1", "hex fallback, got '%s'", m.text.c_str());
    }
    // a truncated 7-bit message: only the whole septets count (9 bits give one character)
    {
        Bits payload = pack7({0x48});   // 7 bits of H, then the 2 bit tail of the octet
        payload.resize(9);
        SdsMsg m;
        CHECK(parseSdsData(sdsWith(0x02, 0, payload), m) && m.text == "H", "whole septets only, got '%s'", m.text.c_str());
    }
    return testSummary("test_tetra_sdstext");
}
