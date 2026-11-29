// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Auracast: extended header, AuxPtr, SyncInfo, BASE and announcement data round-trip, CRC of the periodic train (auracast.h, auracast_gen.h).
#include "dect2/auracast/auracast_gen.h"
#include "dect2/ble/ble_proto.h"
#include <cstdio>
#include <cstring>
using namespace dect2;
using namespace dect2::auracast;
#include "../common/test_util.h"

int main() {
    GenConfig c;
    const auto pdu = makeAuxAdv(c);
    ExtPdu e;
    CHECK(parseExt(pdu.data(), pdu.size(), e), "parse AUX_ADV_IND");
    CHECK(e.hasAdvA && !memcmp(e.advA, c.advA, 6) && e.sid == c.sid && e.did == c.did && e.txPower == 0, "header fields");
    CHECK(e.hasSync && e.sync.aa == c.syncAa && e.sync.crcInit == c.syncCrcInit && e.sync.usedChannels() == 37 && e.sync.intervalUnits == 16 && e.sync.us300 && e.sync.offsetUnits == 100 && e.sync.eventCounter == 7 && e.sync.sca == 2, "SyncInfo");
    Announce a;
    parseAnnounce(e.data, a);
    CHECK(a.hasId && a.broadcastId == c.broadcastId && a.name == c.name && a.hasPublic && !a.encrypted && a.standardQuality && a.highQuality, "announcement");
    GenConfig enc = c; enc.features = 0x01;
    ExtPdu e2; Announce a2;
    const auto p2 = makeAuxAdv(enc);
    CHECK(parseExt(p2.data(), p2.size(), e2), "parse encrypted");
    parseAnnounce(e2.data, a2);
    CHECK(a2.encrypted && !a2.standardQuality, "encrypted flag");

    // the periodic packet: BASE and BIGInfo, byte for byte
    const auto sp = makeAuxSync(c);
    ExtPdu s; Announce b;
    CHECK(parseExt(sp.data(), sp.size(), s), "parse AUX_SYNC_IND");
    parseAnnounce(s.data, b); parseAcad(s.acad, b);
    CHECK(b.hasBase && b.base.presentationDelayUs == 40000 && b.base.subgroups.size() == 1 && b.base.numBis() == 2, "BASE shape");
    const BaseSubgroup& g = b.base.subgroups[0];
    CHECK(g.codingFormat == 6 && g.samplingHz == 48000 && g.frameMs == 10 && g.octets == 100 && g.programInfo == "Gate 12 announcements" && g.language == "eng" && g.streamingContexts == 4, "subgroup codec / metadata");
    CHECK(g.bisIndex.size() == 2 && g.bisIndex[1] == 2 && g.bisChanAlloc[0] == 1 && g.bisChanAlloc[1] == 2, "BIS entries");
    CHECK(buildBase(b.base) == buildBase(defaultBase()), "BASE re-encodes byte-exact");
    CHECK(b.hasBig && !b.bigEncrypted && b.bigInfo.size() == kBigInfoPlain && b.bigInfo[5] == (uint8_t)(5 * 7 + 3), "BIGInfo");
    GenConfig eb = c; eb.bigInfo.assign(kBigInfoEncrypted, 0x5A);
    ExtPdu s3; Announce b3; const auto p3 = makeAuxSync(eb);
    CHECK(parseExt(p3.data(), p3.size(), s3), "parse encrypted BIGInfo");
    parseAcad(s3.acad, b3);
    CHECK(b3.bigEncrypted, "BIGInfo length says encrypted");

    // BIGInfo: layout is 33 / 57 octets and every field survives a build and parse, at the field limits too
    for (int enc = 0; enc < 2; enc++) {
        BigInfo bi; bi.offset = 0x3ABC; bi.offsetUnits300 = true; bi.isoIntervalUnits = 8; bi.numBis = 2; bi.nse = 4; bi.bn = 2; bi.subInterval = 1500; bi.pto = 1;
        bi.bisSpacing = 3000; bi.irc = 2; bi.maxPdu = 100; bi.seedAa = 0x78E52493; bi.sduInterval = 10000; bi.maxSdu = 100; bi.baseCrcInit = 0xBEEF;
        bi.chMap = 0x1FFFFFFFFFULL; bi.phy = 1; bi.payloadCount = 0x7FFFFFFFFFULL; bi.framed = true; bi.encrypted = enc != 0;
        for (int i = 0; i < 8; i++) bi.giv[i] = (uint8_t)(0x10 + i);
        for (int i = 0; i < 16; i++) bi.gskd[i] = (uint8_t)(0xA0 + i);
        const auto bb = buildBigInfo(bi); BigInfo r;
        CHECK(bb.size() == (enc ? kBigInfoEncrypted : kBigInfoPlain) && parseBigInfo(bb.data(), bb.size(), r), "BIGInfo size / parse");
        CHECK(r.offset == bi.offset && r.offsetUnits300 && r.isoIntervalUnits == 8 && r.numBis == 2 && r.nse == 4 && r.bn == 2 && r.subInterval == 1500 && r.pto == 1 && r.bisSpacing == 3000 && r.irc == 2 && r.maxPdu == 100, "BIGInfo timing fields");
        CHECK(r.seedAa == 0x78E52493 && r.sduInterval == 10000 && r.maxSdu == 100 && r.baseCrcInit == 0xBEEF && r.chMap == bi.chMap && r.phy == 1 && r.payloadCount == bi.payloadCount && r.framed, "BIGInfo identity fields");
        CHECK(r.encrypted == bi.encrypted && (!enc || (!memcmp(r.giv, bi.giv, 8) && !memcmp(r.gskd, bi.gskd, 16))), "BIGInfo GIV / GSKD");
        CHECK(r.offsetUs() == 0x3ABC * 300.0 && r.isoIntervalUs() == 10000.0, "BIGInfo times");
    }
    { BigInfo r; uint8_t z[40] = {}; CHECK(!parseBigInfo(z, 32, r) && !parseBigInfo(z, 34, r) && !parseBigInfo(z, 33, r), "BIGInfo bad length / all zero"); }

    // AuxPtr round trip, and malformed input never parses
    ExtPdu x; x.advMode = 1; x.hasAux = true; x.aux.channel = 21; x.aux.us300 = true; x.aux.offsetUnits = 1234; x.aux.phy = 1; x.sid = 5; x.did = 0xABC;
    const auto px = buildExt(x);
    ExtPdu y;
    CHECK(parseExt(px.data(), px.size(), y) && y.hasAux && y.aux.channel == 21 && y.aux.us300 && y.aux.offsetUnits == 1234 && y.aux.phy == 1 && y.aux.offsetUs() == 1234 * 300.0 && y.sid == 5 && y.did == 0xABC && y.advMode == 1, "AuxPtr");
    int bad = 0;
    for (size_t n = 0; n < pdu.size(); n++) { ExtPdu t; if (parseExt(pdu.data(), n, t) && n != pdu.size()) bad++; }
    CHECK(bad == 0, "%d truncated PDUs parsed", bad);
    uint8_t junk[40]; for (int i = 0; i < 40; i++) junk[i] = (uint8_t)(i * 91 + 7);
    for (int i = 0; i < 40; i++) { ExtPdu t; parseExt(junk, (size_t)i, t); Base bb; parseBase(junk, (size_t)i, bb); }

    // CRC of the periodic train uses the SyncInfo's init: any flipped bit is caught, the wrong init is not accepted
    const uint32_t crc = ble::crc24(sp.data(), sp.size(), c.syncCrcInit);
    int caught = 0;
    for (size_t i = 0; i < sp.size() * 8; i++) { auto q = sp; q[i / 8] ^= (uint8_t)(1 << (i % 8)); if (ble::crc24(q.data(), q.size(), c.syncCrcInit) != crc) caught++; }
    CHECK(caught == (int)sp.size() * 8, "CRC caught %d of %zu flips", caught, sp.size() * 8);
    CHECK(ble::crc24(sp.data(), sp.size(), ble::kAdvCrcInit) != crc, "init matters");
    return testSummary("auracast_proto");
}
