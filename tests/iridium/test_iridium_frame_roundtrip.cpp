// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Builders -> decoder: every frame type bit-exact, pager messages in parts through the assembler, bit errors injected at the bit level
// (single errors everywhere, random double errors), random bits that must not be taken for a frame, and the cost of one decode.
#include "dect2/iridium/iridium_frame.h"
#include "dect2/iridium/iridium_net.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <random>
using namespace dect2;
#include "../common/test_util.h"

typedef std::vector<uint8_t> Bits;
static IridiumFrame dec(const Bits& b, double ref = 0) {
    IridiumBurstBits x; x.bits = b; x.refUnixTime = ref;
    return decodeIridiumBurst(x);
}

int main() {
    std::mt19937 rng(12345);
    // ---- IRA: positions over the globe, 0 to 12 pages ----
    for (int k = 0; k < 300; k++) {
        int sat = rng() % 128, beam = rng() % 48;
        double lat = (int(rng() % 17000) - 8500) / 100.0, lon = (int(rng() % 36000) - 18000) / 100.0, alt = k % 2 ? 780 : 2 + rng() % 8;
        if (alt < 100) alt = 0;   // a beam centre on the ground
        int np = k % 13;
        std::vector<uint32_t> t;
        for (int i = 0; i < np; i++) t.push_back(rng());
        Bits b = iridiumBuildIra(sat, beam, lat, lon, alt, t);
        IridiumFrame f = dec(b);
        CHECK(f.type == IridiumType::IRA && f.ok && f.corrected == 0, "IRA %d: %s ok %d", k, f.typeName.c_str(), f.ok);
        CHECK(f.satId == sat && f.beamId == beam && f.paged == np, "IRA %d: sat %d/%d beam %d/%d paged %d/%d", k, f.satId, sat, f.beamId, beam, f.paged, np);
        if (alt > 100) {   // positions are in 4 km units: a few km, about 0.04 degrees at orbit height
            double dl = std::fabs(f.lat - lat), dn = std::fabs(std::remainder(f.lon - lon, 360.0));
            CHECK(dl < 0.1 && (dn < 0.1 / std::max(0.2, std::cos(lat * M_PI / 180))) && std::fabs(f.altKm - alt) < 6, "IRA %d: pos %.3f/%.3f alt %.1f for %.3f/%.3f alt %.0f", k, f.lat, f.lon, f.altKm, lat, lon, alt);
        }
    }
    // ---- IBC and the Iridium time ----
    {
        double t0 = 1.7676e9;   // before the epoch change of 2026-01-14
        for (double t : { 1.4e9, 1.5e9, 1.6e9, 1.76e9, 1.7684e9, 1.78e9, 1.85e9, 1.95e9 }) {
            Bits b = iridiumBuildIbc(28, 24, t);
            CHECK(b.size() == 262, "IBC length");
            IridiumFrame f = dec(b, t);
            CHECK(f.type == IridiumType::IBC && f.ok && f.satId == 28 && f.beamId == 24 && f.hasTime, "IBC at %.0f: %s", t, f.typeName.c_str());
            CHECK(std::fabs(f.unixTime - t) < 0.06, "IBC time %.2f for %.2f", f.unixTime, t);
        }
        (void)t0;
        for (int s : { 0, 1, 66, 127 }) for (int bm : { 0, 1, 47, 63 }) {
            IridiumFrame f = dec(iridiumBuildIbc(s, bm, 1.78e9), 1.78e9);
            CHECK(f.satId == s && f.beamId == bm, "IBC ids %d/%d", f.satId, f.beamId);
        }
        // the clock of this computer decides when no reference is given
        IridiumFrame f = dec(iridiumBuildIbc(28, 24, 1.77e9));
        CHECK(f.hasTime && std::fabs(f.unixTime - 1.77e9) < 400e6, "IBC without reference");
        // 2026-01-14 18:08:00 UTC is where the epoch changed: the same counter value reads 10.8 years apart either side
        for (double t : { 1.45e9, 1.6e9, 1.7e9, 1.7684e9, 1.79e9 }) {
            uint32_t l = iridiumLbfcFromTime(t);
            for (double off : { -3e6, 0.0, 3e6 })   // a reference clock that is a month out still picks the right era
                CHECK(std::fabs(iridiumTimeFromLbfc(l, t + off) - t) < 0.06, "era at %.0f with reference %+.0f", t, off);
        }
    }
    // ---- IDA ----
    for (int len = 1; len <= 20; len++) for (int ctr = 0; ctr < 8; ctr += 3) {
        std::vector<uint8_t> p;
        for (int i = 0; i < len; i++) p.push_back(rng());
        Bits b = iridiumBuildIda(p, ctr, len & 1);
        CHECK(b.size() == 358, "IDA length %zu", b.size());
        IridiumFrame f = dec(b);
        static const char* hx = "0123456789abcdef";
        std::string want;
        for (uint8_t c : p) { want += hx[c >> 4]; want += hx[c & 15]; }
        CHECK(f.type == IridiumType::IDA && f.ok && f.crcOk && f.hex == want && f.idaLen == len && f.idaCtr == ctr && f.idaCont == bool(len & 1),
              "IDA len %d ctr %d: %s ok %d crc %d hex %s", len, ctr, f.typeName.c_str(), f.ok, f.crcOk, f.hex.c_str());
    }
    // ---- IDA "empty" frames that carry the 8-slot table (IridiumIdleSlot) ----
    {
        // slots 0-5 used, 6-7 unused: valid, slot, A, marker 1, B, 0, C; unused = 0, slot, A = 127, zeros
        const int A[6] = { 3, 44, 97, 81, 18, 70 }, B[6] = { 11, 2, 14, 0, 8, 5 }, C[6] = { 0, 2, 6, 3, 0, 5 };
        Bits tb;
        auto put = [&](uint32_t v, int n) { for (int i = n - 1; i >= 0; i--) tb.push_back(uint8_t((v >> i) & 1)); };
        for (int k = 0; k < 8; k++) {
            if (k < 6) { put(1, 1); put(uint32_t(k), 3); put(uint32_t(A[k]), 7); put(1, 1); put(uint32_t(B[k]), 4); put(0, 1); put(uint32_t(C[k]), 3); }
            else { put(0, 1); put(uint32_t(k), 3); put(127, 7); put(0, 9); }
        }
        std::vector<uint8_t> pay;
        for (size_t i = 0; i < 160; i += 8) { uint8_t v = 0; for (int j = 0; j < 8; j++) v = uint8_t(v << 1 | tb[i + j]); pay.push_back(v); }
        IridiumFrame f = dec(iridiumBuildIdaRaw(pay, 0, 5, false));
        CHECK(f.type == IridiumType::IDA && f.idaLen == 0 && f.idaIdle && f.idleSlots.size() == 6 && f.hex.size() == 40, "idle table: idle %d slots %zu hex %s",
              f.idaIdle, f.idleSlots.size(), f.hex.c_str());
        for (size_t k = 0; k < f.idleSlots.size() && k < 6; k++)
            CHECK(f.idleSlots[k].slot == int(k) && f.idleSlots[k].a == A[k] && f.idleSlots[k].b == B[k] && f.idleSlots[k].c == C[k], "idle slot %zu: %d %d/%d/%d", k,
                  f.idleSlots[k].slot, f.idleSlots[k].a, f.idleSlots[k].b, f.idleSlots[k].c);
        CHECK(!f.ok, "an idle frame is not a data frame (it must stay out of SBD joining)");
        // truly empty frames and random payloads with length 0 are not tables
        IridiumFrame z = dec(iridiumBuildIdaRaw(std::vector<uint8_t>(20, 0), 0, 1, false));
        CHECK(!z.idaIdle && z.idleSlots.empty(), "all-zero IDA read as a table");
        int fake = 0;
        for (int r = 0; r < 200; r++) { std::vector<uint8_t> p(20); for (auto& c : p) c = uint8_t(rng()); fake += dec(iridiumBuildIdaRaw(p, 0, 2, false)).idaIdle; }
        CHECK(fake == 0, "random length-0 payloads read as tables: %d of 200", fake);
        // a data frame with the same bytes is ordinary data
        IridiumFrame d = dec(iridiumBuildIda(pay, 3, false));
        CHECK(d.ok && d.crcOk && !d.idaIdle && d.idaLen == 20, "data frame with table bytes: ok %d idle %d", d.ok, d.idaIdle);
    }
    // ---- pager-channel bursts without the pager header (IridiumFrame::pagerData) ----
    {
        auto burst = [&](const Bits& b, double hz) { IridiumBurstBits x; x.bits = b; x.freqHz = hz; return decodeIridiumBurst(x); };
        int pd = 0, elsewhere = 0, short_ = 0;
        for (int r = 0; r < 50; r++) {
            Bits b(864);
            for (auto& v : b) v = uint8_t(rng() & 1);
            b[0] = b[1] = 1; b[2] = b[3] = 1; b[4] = b[5] = 1; b[6] = b[7] = 1;   // far from the pager header 0011...
            IridiumFrame f = burst(b, 1626.4375e6 + (r % 3) * 10e3);
            pd += f.pagerData && f.typeName == "IPD" && f.hex.size() == 216;
            elsewhere += burst(b, 1626.27e6).pagerData;                 // the ring alert channel: not a pager channel
            short_ += burst(Bits(b.begin(), b.begin() + 400), 1626.4375e6).pagerData;   // too short for a pager burst
        }
        CHECK(pd == 50 && elsewhere == 0 && short_ == 0, "pager data: %d of 50, elsewhere %d, short %d", pd, elsewhere, short_);
        // real pager frames on the same channel stay pager frames
        IridiumFrame m = burst(iridiumBuildMsg(1234, 3, 0, 1, "HELLO"), 1626.4375e6);
        CHECK(m.type == IridiumType::MSG && !m.pagerData, "pager message on a pager channel: %s pagerData %d", m.typeName.c_str(), m.pagerData);
    }
    // ---- voice-like bursts are voice, nothing else ----
    {
        int voice = 0, other = 0;
        for (uint32_t s = 1; s <= 4000; s++) {
            IridiumFrame f = dec(iridiumBuildVoiceLike(s));
            if (f.type == IridiumType::Voice && f.hex.empty()) voice++; else { other++; if (other < 4) printf("voice-like seed %u: %s\n", s, f.typeName.c_str()); }
        }
        CHECK(voice == 4000, "voice-like classified as voice: %d of 4000", voice);
    }
    // ---- pager messages: one to three parts through the assembler ----
    {
        const std::string words[] = { "Hello", "Dubai", "meeting", "at", "10:30", "bring", "the", "keys", "OK", "thanks", "0123456789", "Gate", "B12" };
        for (int len : { 1, 5, 20, 59, 60, 61, 100, 118, 119, 150, 177 }) {
            std::string text;
            while ((int)text.size() < len) text += words[rng() % 13] + " ";
            text = text.substr(0, len);
            if (text.back() == ' ') text.back() = '.';
            auto parts = iridiumBuildMsgParts(123456 + len, 17, text);
            size_t want = len <= 60 ? 1 : (len + 58) / 59;
            CHECK(parts.size() == want, "len %d: %zu parts, expected %zu", len, parts.size(), want);
            // order 0..n-1, then reversed and with a duplicate
            for (int variant = 0; variant < 3; variant++) {
                IridiumMsgAssembler as;
                std::vector<size_t> order;
                for (size_t i = 0; i < parts.size(); i++) order.push_back(variant == 1 ? parts.size() - 1 - i : i);
                if (variant == 2 && parts.size() > 1) order.insert(order.begin() + 1, order[0]);
                std::vector<IridiumPagerMessage> got;
                double now = 1000;
                for (size_t i : order) {
                    IridiumFrame f = dec(parts[i]);
                    CHECK(f.type == IridiumType::MSG && f.ok && f.ric == 123456 + len && f.msgSeq == 17 && f.block == (int)i && f.blocks == (int)parts.size(),
                          "len %d part %zu: %s ok %d ric %d block %d/%d", len, i, f.typeName.c_str(), f.ok, f.ric, f.block, f.blocks);
                    auto o = as.feed(f, now += 3);
                    got.insert(got.end(), o.begin(), o.end());
                }
                CHECK(got.size() == 1 && got[0].complete && got[0].text == text, "len %d variant %d: %zu messages, text '%s'", len, variant, got.size(), got.empty() ? "" : got[0].text.c_str());
            }
        }
        // a message that heard only two of three parts comes out incomplete after 2000 s, with the gap marked
        auto parts = iridiumBuildMsgParts(3551234, 3, std::string(150, 'x'));
        IridiumMsgAssembler as;
        auto o1 = as.feed(dec(parts[0]), 10), o2 = as.feed(dec(parts[2]), 20);
        CHECK(o1.empty() && o2.empty(), "no message before it is complete");
        auto o3 = as.feed(IridiumFrame(), 1500);
        CHECK(o3.empty(), "not yet expired");
        auto o4 = as.feed(IridiumFrame(), 2100);
        CHECK(o4.size() == 1 && !o4[0].complete && o4[0].text.find("[missing]") != std::string::npos && o4[0].ric == 3551234, "incomplete after timeout: %zu", o4.size());
        // the same message heard again after it completed is not given twice
        IridiumMsgAssembler a2;
        auto one = iridiumBuildMsgParts(42, 1, "again and again");
        size_t n1 = a2.feed(dec(one[0]), 10).size(), n2 = a2.feed(dec(one[0]), 20).size();
        CHECK(n1 == 1 && n2 == 0, "repeat: %zu then %zu", n1, n2);
        // a wrong text checksum never completes
        Bits bad = iridiumBuildMsg(7, 2, 0, 1, "abc");
        IridiumFrame fb = dec(bad);
        fb.msgChecksum ^= 1;
        IridiumMsgAssembler a3;
        CHECK(a3.feed(fb, 1).empty(), "bad text checksum accepted");
    }
    // ---- numeric pager messages ----
    for (std::string digits : { "5", "12345", "0123456789", "5551234567890123456789" }) {
        IridiumFrame f = dec(iridiumBuildMsgBcd(777, 9, digits));
        CHECK(f.type == IridiumType::MSG && f.ok && f.msgFmt == 3 && f.ric == 777 && f.msgSeq == 9 && f.msgText == digits, "BCD '%s': %s ok %d text '%s'", digits.c_str(), f.typeName.c_str(), f.ok, f.msgText.c_str());
        IridiumMsgAssembler as;
        auto o = as.feed(f, 5);
        CHECK(o.size() == 1 && o[0].complete && o[0].text == digits, "BCD assembled '%s'", digits.c_str());
    }
    // ---- time/location frames: the fixed header of iridium-toolkit (11 then 94 zeros) and 768 symbol bits ----
    {
        Bits t(96, 0); t[0] = t[1] = 1;
        for (int i = 0; i < 768; i++) t.push_back(rng() & 1);
        IridiumFrame f = dec(t);
        CHECK(f.type == IridiumType::ITL && f.ok, "ITL: %s ok %d", f.typeName.c_str(), f.ok);
        t[5] ^= 1; t[60] ^= 1;
        f = dec(t);
        CHECK(f.type == IridiumType::ITL && f.corrected == 2, "ITL with two header errors: %s corrected %d", f.typeName.c_str(), f.corrected);
    }
    // ---- bit errors ----
    struct Case { const char* name; Bits bits; IridiumType type; };
    std::vector<Case> cases;
    cases.push_back({ "IRA", iridiumBuildIra(16, 37, 28.8, 27.0, 780, { 0x113dbaf8, 0x0ca5b2e2 }), IridiumType::IRA });
    cases.push_back({ "IBC", iridiumBuildIbc(28, 24, 1.77e9), IridiumType::IBC });
    cases.push_back({ "MSG", iridiumBuildMsg(3525766, 30, 0, 1, "Meet at the north gate at 18:45, bring the signed forms"), IridiumType::MSG });
    cases.push_back({ "IDA", iridiumBuildIda({ 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12 }, 2, false), IridiumType::IDA });
    cases.push_back({ "ISY", iridiumBuildIsy(), IridiumType::ISY });
    for (auto& c : cases) {
        IridiumFrame ref = dec(c.bits);
        CHECK(ref.type == c.type && ref.ok, "%s clean: %s ok %d", c.name, ref.typeName.c_str(), ref.ok);
        auto same = [&](const IridiumFrame& f) {
            return f.type == ref.type && f.ok && f.satId == ref.satId && f.beamId == ref.beamId && f.paged == ref.paged && f.ric == ref.ric && f.msgText == ref.msgText &&
                   f.hex == ref.hex && std::fabs(f.lat - ref.lat) < 1e-9 && std::fabs(f.lon - ref.lon) < 1e-9 && std::fabs(f.unixTime - ref.unixTime) < 1e-6;
        };
        int single = 0, singleBad = 0;
        for (size_t i = 0; i < c.bits.size(); i++) {
            Bits e = c.bits; e[i] ^= 1;
            IridiumFrame f = dec(e);
            if (c.type == IridiumType::ISY ? (f.type == IridiumType::ISY) : same(f)) single++;
            else { singleBad++; if (singleBad <= 3) printf("  %s: one error at bit %zu gives %s ok %d\n", c.name, i, f.typeName.c_str(), f.ok); }
        }
        CHECK(singleBad == 0, "%s: %d of %zu single errors not decoded", c.name, singleBad, c.bits.size());
        int dbl = 0, dblN = 400;
        for (int k = 0; k < dblN; k++) {
            Bits e = c.bits;
            size_t a = rng() % e.size(), b = rng() % e.size();
            if (a == b) b = (b + 1) % e.size();
            e[a] ^= 1; e[b] ^= 1;
            IridiumFrame f = dec(e);
            if (c.type == IridiumType::ISY ? (f.type == IridiumType::ISY) : same(f)) dbl++;
            else if (printf(""), true) printf("  %s: errors at %zu and %zu give %s ok %d\n", c.name, a, b, f.typeName.c_str(), f.ok);
        }
        printf("%s: %zu single errors all decoded; two random errors decoded %d of %d\n", c.name, c.bits.size(), dbl, dblN);
        // two errors are within the codes' reach, except in the short header codes (a single error each): the IRA and the MSG must pass all
        if (c.type == IridiumType::IRA) CHECK(dbl == dblN, "IRA double errors %d of %d", dbl, dblN);
        else CHECK(dbl >= dblN * 9 / 10, "%s double errors %d of %d", c.name, dbl, dblN);
    }
    // ---- bursts cut short at every length, odd lengths, uplink, nothing at all ----
    for (auto& c : cases) {
        int ira = 0, iraOk = 0;
        for (size_t len = 0; len <= c.bits.size(); len++) {
            Bits cut(c.bits.begin(), c.bits.begin() + len);
            IridiumFrame f = dec(cut);
            if (c.type == IridiumType::IRA && len >= 96) { ira++; iraOk += f.type == IridiumType::IRA && f.ok && f.satId == 16 && f.beamId == 37; }
            IridiumBurstBits u; u.bits = cut; u.downlink = false;
            (void)decodeIridiumBurst(u);
        }
        if (c.type == IridiumType::IRA) CHECK(ira == iraOk, "IRA cut after its header: %d of %d decoded", iraOk, ira);
    }
    // ---- random bits ----
    {
        int n = 200000, cls[13] = {0};
        for (int k = 0; k < n; k++) {
            Bits b(100 + rng() % 330);
            for (auto& x : b) x = rng() & 1;
            IridiumFrame f = dec(b);
            if (f.ok) cls[int(f.type)]++;
        }
        printf("random bursts (%d) that look like a good frame: IRA %d IBC %d ISY %d ITL %d MSG %d IDA %d IIP %d IIU %d IMS %d voice %d other-typed %d\n", n, cls[1], cls[2], cls[3], cls[4], cls[5], cls[6], cls[7], cls[10], cls[11], cls[12], cls[0]);
        // A burst reaching this layer has passed the unique word, so chance matches are rarer still; the bound is 1e-4 per burst.
        int taken = cls[int(IridiumType::IRA)] + cls[int(IridiumType::IBC)] + cls[int(IridiumType::MSG)] + cls[int(IridiumType::IDA)] + cls[int(IridiumType::ISY)];
        CHECK(taken <= n / 10000 && cls[int(IridiumType::MSG)] + cls[int(IridiumType::IDA)] + cls[int(IridiumType::ISY)] == 0, "random bits taken for a frame that carries data: %d", taken);
    }
    // ---- 5.1: IBC in full, IAQ, link control meanings, Reed-Solomon ----
    {
        std::vector<IridiumAssignment> as(2);
        as[0].randomId = 0xA7; as[0].timeslot = 3; as[0].ulSubband = 17; as[0].dlSubband = 9; as[0].access = 5; as[0].dtoa = -37; as[0].dfoa = 41;
        as[1].empty = true;
        IridiumFrame f = dec(iridiumBuildIbcFull(33, 12, 1, 1, 0xA5C3, 21, 5, 0, 0, 44, as), 1.78e9);
        CHECK(f.type == IridiumType::IBC && f.ok && f.hasBc && f.satId == 33 && f.beamId == 12, "IBC full header");
        CHECK(f.bcSlot == 1 && f.svBlocking == 1 && f.acqClasses == 0xA5C3 && f.acqSubband == 21 && f.acqChannels == 5, "IBC full acquisition fields");
        CHECK(f.bcInfoType == 0 && f.maxUlPower == 44, "IBC max uplink power %d", f.maxUlPower);
        CHECK(f.assignments.size() == 2 && !f.assignments[0].empty && f.assignments[1].empty, "IBC assignments %zu", f.assignments.size());
        const IridiumAssignment& a = f.assignments[0];
        CHECK(a.randomId == 0xA7 && a.timeslot == 3 && a.ulSubband == 17 && a.dlSubband == 9 && a.access == 5 && a.dtoa == -37 && a.dfoa == 41,
              "IBC assignment round trip: rid %d ts %d ul %d dl %d acc %d dtoa %d dfoa %d", a.randomId, a.timeslot, a.ulSubband, a.dlSubband, a.access, a.dtoa, a.dfoa);
        IridiumFrame g = dec(iridiumBuildIbcFull(5, 3, 0, 0, 0xffff, 1, 1, 2, 1.78e9, 0, {}), 1.78e9);
        CHECK(g.ok && g.bcInfoType == 2 && g.hasTmsiExpiry && std::fabs(g.tmsiExpiryUnix - 1.78e9) < 0.1, "IBC TMSI expiry");
        IridiumFrame h = dec(iridiumBuildIbcFull(5, 3, 0, 0, 0xffff, 1, 1, 1, 1.78e9, 0, {}), 1.78e9);
        CHECK(h.ok && h.hasTime && std::fabs(h.unixTime - 1.78e9) < 0.1, "IBC time info");
    }
    {
        for (int fl = 0; fl < 16; fl += 5) for (int rid : { 0, 1, 0x5a, 0xff }) {
            IridiumBurstBits x; x.bits = iridiumBuildIaq(fl, rid); x.downlink = false;
            IridiumFrame f = decodeIridiumBurst(x);
            CHECK(f.type == IridiumType::IAQ && f.ok && f.crcOk && f.aqFlags == fl && f.aqRid == rid, "IAQ %d/%d: %s ok %d flags %d rid %d", fl, rid, f.typeName.c_str(), f.ok, f.aqFlags, f.aqRid);
            x.bits[10] ^= 1; x.bits[11] ^= 1;   // flip one symbol: the CRC must fail
            IridiumFrame bad = decodeIridiumBurst(x);
            CHECK(!bad.ok && !bad.crcOk, "IAQ with a wrong symbol must fail its CRC");
        }
    }
    {
        // handoff response: lcw2 = ft 2 | code 3 = 0x23; lcw3 bits (21): cand[2]=1, denied[3]=0, ref[4]=1, slot[6:8]=2, up[8:13]=19, down[13:18]=7, access[18:21]=4
        uint32_t l3 = (1u << 18) | (1u << 16) | (2u << 13) | (19u << 8) | (7u << 3) | 4u;
        IridiumFrame f = dec(iridiumBuildLcwFrame(0, 0x23, int(l3), Bits(312, 0)));
        CHECK(f.lcwName == "handoff_resp" && f.hoSecondary && !f.hoDenied && f.hoSlot == 3 && f.hoSbUp == 19 && f.hoSbDown == 7 && f.hoAccess == 5,
              "handoff response: %s sec %d slot %d up %d dn %d acc %d", f.lcwName.c_str(), f.hoSecondary, f.hoSlot, f.hoSbUp, f.hoSbDown, f.hoAccess);
        IridiumFrame m = dec(iridiumBuildLcwFrame(0, 0x0c, (2 << 2) | 3, Bits(312, 0)));
        CHECK(m.lcwName == "maint" && m.lcwLqi == 3 && m.lcwPower == 2, "maint lqi %d power %d", m.lcwLqi, m.lcwPower);
    }
    {
        // RS8: IIR (checksum good) and IIQ, I38 in the inband-signalling slot; then 3 byte errors that the code must repair
        std::vector<uint8_t> msg(31);
        for (int i = 0; i < 31; i++) msg[size_t(i)] = uint8_t(i * 7 + 3);
        std::vector<uint8_t> sealed = iridiumRs8Seal(msg);
        auto pay = [](const std::vector<uint8_t>& by39) { Bits b; for (uint8_t v : by39) for (int i = 7; i >= 0; i--) b.push_back((v >> i) & 1); return b; };
        std::vector<uint8_t> w = iridiumRs8Encode(sealed);
        IridiumFrame r = dec(iridiumBuildLcwFrame(1, 0x01, 0x1234, pay(w)));
        CHECK(r.type == IridiumType::IIR && r.ok && r.rsState == 1, "IIR: %s rs %d", r.typeName.c_str(), r.rsState);
        std::vector<uint8_t> w2 = w; w2[3] ^= 0x5a; w2[17] ^= 0x01; w2[35] ^= 0xff;   // two in the message, one in a check byte
        IridiumFrame c = dec(iridiumBuildLcwFrame(1, 0x01, 0x1234, pay(w2)));
        CHECK(c.type == IridiumType::IIR && c.ok && c.rsState == 2 && c.hex == r.hex, "RS8 corrected frame: %s rs %d", c.typeName.c_str(), c.rsState);
        std::vector<uint8_t> w3 = iridiumRs8Encode(msg);   // checksum not sealed: IIQ
        IridiumFrame q = dec(iridiumBuildLcwFrame(1, 0x01, 0x1234, pay(w3)));
        CHECK(q.type == IridiumType::IIQ && q.ok && q.iiqFlags == (msg[0] | (msg[1] << 8)) % 8, "IIQ: %s flags %d", q.typeName.c_str(), q.iiqFlags);
        IridiumFrame t3 = dec(iridiumBuildLcwFrame(3, 0x05, 0x0abcd, pay(w)));
        CHECK(t3.type == IridiumType::I38 && t3.ok, "I38: %s", t3.typeName.c_str());
        std::vector<uint8_t> s42(42);
        for (int i = 0; i < 42; i++) s42[size_t(i)] = uint8_t((i * 5 + 1) & 63);
        Bits b6 = iridiumRs6Encode(s42);
        IridiumFrame t6 = dec(iridiumBuildLcwFrame(3, 0x05, 0x0abcd, b6));
        CHECK(t6.type == IridiumType::I36 && t6.ok && t6.rsState == 1, "I36: %s", t6.typeName.c_str());
        Bits b6e = b6; b6e[12] ^= 1; b6e[100] ^= 1; b6e[200] ^= 1;
        IridiumFrame t6e = dec(iridiumBuildLcwFrame(3, 0x05, 0x0abcd, b6e));
        CHECK(t6e.type == IridiumType::I36 && t6e.rsState == 2 && t6e.hex == t6.hex, "I36 corrected: %s", t6e.typeName.c_str());
        Bits junk(312); std::mt19937 jr(9); for (auto& x : junk) x = jr() & 1;
        IridiumFrame u = dec(iridiumBuildLcwFrame(1, 0x01, 0x1234, junk));
        CHECK(u.type == IridiumType::IIU, "random data in an IP slot stays IIU: %s", u.typeName.c_str());
    }
    {   // network statistics: a request that gets a grant with the same random id within 5 s counts as answered
        IridiumNetStats ns;
        std::vector<IridiumAssignment> as(1);
        as[0].randomId = 77; as[0].timeslot = 1; as[0].access = 1;
        auto aq = [&](int rid, double t) { IridiumBurstBits x; x.bits = iridiumBuildIaq(3, rid); x.downlink = false; ns.feed(decodeIridiumBurst(x), t); };
        aq(77, 10.0); aq(12, 10.5);
        ns.feed(dec(iridiumBuildIbcFull(9, 4, 0, 0, 0x00ff, 2, 1, 0, 0, 30, as), 1.78e9), 11.0);
        IridiumNetwork n = ns.snapshot(12.0);
        CHECK(n.requestsPerMin == 2 && n.grantsPerMin == 1 && std::fabs(n.answeredPct - 50.f) < 0.1f, "net: req %d grants %d answered %.0f", n.requestsPerMin, n.grantsPerMin, n.answeredPct);
        CHECK(n.beams.size() == 1 && n.beams[0].accessClasses == 0x00ff && n.beams[0].maxUlPower == 30 && n.beams[0].grantsPerMin == 1, "net: beam load");
        IridiumNetwork later = ns.snapshot(200.0);
        CHECK(later.requestsPerMin == 0 && later.answeredPct < 0 && later.beams[0].grantsPerMin == 0, "net: old events expire");
    }
    // ---- cost ----
    {
        std::vector<Bits> set;
        for (auto& c : cases) set.push_back(c.bits);
        set.push_back(iridiumBuildVoiceLike(1));
        auto t0 = std::chrono::steady_clock::now();
        int n = 0;
        for (int r = 0; r < 4000; r++) for (auto& b : set) { IridiumFrame f = dec(b); n += f.ok; }
        double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count() / (4000.0 * set.size());
        printf("decode: %.1f microseconds per burst (%d ok)\n", us, n);
        CHECK(us < 500, "decode too slow: %.1f us", us);
    }
    if (fails) { printf("%d failure(s)\n", fails); return 1; }
    printf("OK\n");
    return 0;
}
