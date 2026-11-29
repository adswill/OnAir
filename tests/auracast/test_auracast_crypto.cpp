// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Encrypted Auracast: the key functions against the Core specification's sample data (vol 6 part C section 6: h8 and the Group Session Key of the
// Broadcast Code "Borne House"), the BIS CCM round trip with a wrong key and a damaged PDU, and a whole encrypted BIG on a wide capture: the right
// Broadcast Code gives every SDU byte exact (also with a carrier offset and noise), no code and a wrong code give none and say why.
#include "dect2/auracast/auracast_crypto.h"
#include "dect2/auracast/auracast_gen.h"
#include "dect2/auracast/auracast_rx.h"
#include <cstdio>
#include <cstring>
#include <set>
#include <string>
using namespace dect2;
#include "../common/test_util.h"

namespace {
std::vector<uint8_t> hex(const char* s) {
    std::vector<uint8_t> v; int hi = -1;
    for (; *s; s++) {
        int d = *s >= '0' && *s <= '9' ? *s - '0' : *s >= 'a' && *s <= 'f' ? *s - 'a' + 10 : -1;
        if (d < 0) continue;
        if (hi < 0) hi = d; else { v.push_back((uint8_t)(hi << 4 | d)); hi = -1; }
    }
    return v;
}
std::vector<uint8_t> rev(std::vector<uint8_t> v) { return std::vector<uint8_t>(v.rbegin(), v.rend()); }

auracast::GenConfig mk(const std::string& code, const std::vector<uint8_t>& gskdBeSample) {
    auracast::GenConfig g;
    g.seconds = 1.0;
    auracast::BigGen& b = g.big;
    b.on = true; b.sduLen = 50; b.sduJitter = 10; b.broadcastCode = code;
    auracast::BigInfo& i = b.info;
    i.numBis = 2; i.nse = 2; i.bn = 1; i.pto = 0; i.irc = 2; i.maxPdu = 60;
    i.isoIntervalUnits = 16; i.subInterval = 800; i.bisSpacing = 1600;
    i.seedAa = 0x78E52493; i.baseCrcInit = 0xA5C3; i.phy = 0;
    i.sduInterval = 20000; i.maxSdu = 60; i.framed = false;
    i.chMap = 1ull << 10 | 1ull << 11;
    i.encrypted = true;
    const std::vector<uint8_t> gskd = rev(gskdBeSample);                    // the BIGInfo carries the least significant octet first
    std::memcpy(i.gskd, gskd.data(), 16);
    for (int k = 0; k < 8; k++) i.giv[k] = (uint8_t)(0x30 + 7 * k);
    return g;
}

struct R { int good = 0, wrong = 0; uint64_t mic = 0; bool key = false, enc = false; std::string status; };
R run(const auracast::GenConfig& g, bool giveCode, const std::string& code) {
    AuracastReceiver rx;
    rx.configure(g.rate, g.centerHz);
    if (giveCode) CHECK(rx.setBroadcastCode(g.broadcastId, code), "code accepted");
    const auto cap = auracast::makeCapture(g);
    std::vector<AuracastSdu> all;
    for (size_t i = 0; i < cap.size(); i += 4096) {
        rx.feed(cap.data() + i, std::min<size_t>(4096, cap.size() - i));
        auto v = rx.takeSdus(); all.insert(all.end(), v.begin(), v.end());
    }
    R r;
    std::set<std::pair<int, uint64_t>> seen;
    for (const auto& s : all) {
        if (s.data != auracast::testSdu(s.bis, s.index, g)) r.wrong++;
        else if (seen.insert({s.bis, s.index}).second) r.good++;
    }
    const auto bc = rx.broadcasts();
    if (bc.size() == 1) { r.mic = bc[0].bisMicFailures; r.key = bc[0].keyKnown; r.enc = bc[0].bigEncrypted; r.status = bc[0].audioStatus; }
    return r;
}
}

int main() {
    // Core spec vol 6 part C 6: h8
    {
        uint8_t o[16];
        auracast::h8(hex("ec0234a3 57c8ad05 341010a6 0a397d9b").data(), hex("1536d18d e3d20df9 9b7044c1 2f9ed5ba").data(), 0xcc030148u, o);
        CHECK(std::memcmp(o, hex("e5e5beba ae7228e7 22a38904 ed350f6d").data(), 16) == 0, "h8 sample");
    }
    // Group Session Key of "Borne House" (the o-slash is UTF-8 C3 B8): IGLTK, GLTK and GSK
    const std::string code = "B\xC3\xB8rne House";
    const auto gskdBe = hex("55188b3d 32f6bb9a 900afcfb eed4e72a");
    {
        uint8_t oct[16], w[16], salt[16] = {0}, igltk[16], gltk[16], gsk[16];
        CHECK(auracast::broadcastCodeOctets(code, oct), "code fits");
        for (int i = 0; i < 16; i++) w[i] = oct[15 - i];
        CHECK(std::memcmp(w, hex("00000000 6573756f 4820656e 72b8c342").data(), 16) == 0, "Broadcast Code octets");
        salt[12] = 'B'; salt[13] = 'I'; salt[14] = 'G'; salt[15] = '1';
        auracast::h7(salt, w, igltk);
        CHECK(std::memcmp(igltk, hex("4c0dd74c 2b19aa95 d8982385 5f1001b8").data(), 16) == 0, "IGLTK sample");
        auracast::h6(igltk, 0x42494732u, gltk);
        CHECK(std::memcmp(gltk, hex("c4cd4b83 49b5a18a 02de6620 9017aed3").data(), 16) == 0, "GLTK sample");
        const auto gskd = rev(gskdBe);
        auracast::groupSessionKey(oct, gskd.data(), gsk);
        CHECK(std::memcmp(gsk, hex("be2a16fc 7ac464e7 52301bcc c818812c").data(), 16) == 0, "GSK sample");
        CHECK(!auracast::broadcastCodeOctets("0123456789abcdefX", oct), "17 octets refused");
    }
    // CCM of one BIS PDU
    {
        uint8_t gsk[16], giv[8] = {1, 2, 3, 4, 5, 6, 7, 8}, bad[16];
        for (int i = 0; i < 16; i++) { gsk[i] = (uint8_t)(i * 11 + 1); bad[i] = gsk[i]; }
        bad[3] ^= 1;
        const std::vector<uint8_t> pt = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19};
        const uint64_t pc = 0x1234567890ull & ((1ull << 39) - 1);
        auto ct = auracast::bisEncrypt(gsk, giv, 0x78E52493u, pc, 0x01, pt);
        std::vector<uint8_t> out;
        CHECK(ct.size() == pt.size() + 4 && auracast::bisDecrypt(gsk, giv, 0x78E52493u, pc, 0x01, ct.data(), ct.size(), out) && out == pt, "CCM round trip");
        CHECK(auracast::bisDecrypt(gsk, giv, 0x78E52493u, pc, 0x01 | 0x1C, ct.data(), ct.size(), out) && out == pt, "CSSN and CSTF are not authenticated");
        CHECK(!auracast::bisDecrypt(bad, giv, 0x78E52493u, pc, 0x01, ct.data(), ct.size(), out), "wrong key");
        CHECK(!auracast::bisDecrypt(gsk, giv, 0x78E52493u, pc + 1, 0x01, ct.data(), ct.size(), out), "wrong counter");
        ct[5] ^= 0x40;
        CHECK(!auracast::bisDecrypt(gsk, giv, 0x78E52493u, pc, 0x01, ct.data(), ct.size(), out), "damaged PDU");
    }
    // A whole encrypted BIG
    {
        auracast::GenConfig g = mk(code, gskdBe);
        const R ok = run(g, true, code);
        printf("right code: good %d wrong %d mic failures %llu key %d\n", ok.good, ok.wrong, (unsigned long long)ok.mic, ok.key);
        CHECK(ok.enc && ok.key && ok.wrong == 0 && ok.good >= 2 * 40 && ok.mic == 0, "right Broadcast Code");
        CHECK(ok.status.find("encrypted") == std::string::npos, "status after the key: %s", ok.status.c_str());
        g.cfoHz = 15e3; g.snrDb = 28; g.clockPpm = 20;
        const R hard = run(g, true, code);
        printf("right code, 15 kHz offset, 20 ppm, 28 dB: good %d wrong %d\n", hard.good, hard.wrong);
        CHECK(hard.wrong == 0 && hard.good >= 2 * 30, "right code with impairments");
        const R none = run(mk(code, gskdBe), false, "");
        CHECK(none.enc && !none.key && none.good == 0 && none.wrong == 0 && none.mic == 0, "no code: metadata only");
        CHECK(none.status.find("Broadcast Code") != std::string::npos, "no code status: %s", none.status.c_str());
        const R wrong = run(mk(code, gskdBe), true, "Borne House");
        CHECK(wrong.key && wrong.good == 0 && wrong.wrong == 0 && wrong.mic > 20, "wrong code: every PDU fails its MIC (%llu)", (unsigned long long)wrong.mic);
        CHECK(wrong.status.find("does not fit") != std::string::npos, "wrong code status: %s", wrong.status.c_str());
    }
    return testSummary("auracast_crypto");
}
