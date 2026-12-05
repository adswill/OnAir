// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// SIB 3 and SIB 1 of the broadcast channel, parsed from bits written by hand from the TS 25.331 ASN.1 (not from the encoder in umts_bch.cpp), so that the
// encoder and the parser cannot share a mistake.
#include "dect2/umts/umts_bch.h"
#include <cstdio>
#include <string>
#include <vector>
using namespace dect2;
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: " __VA_ARGS__); printf("\n"); fails++; } } while (0)

namespace {
struct Bits {
    std::vector<uint8_t> v;
    void put(uint32_t x, int n) { for (int i = n - 1; i >= 0; i--) v.push_back((x >> i) & 1); }
};
// a 246-bit broadcast block: sfn' (11 bits, 0), the completeSIB payload choice (4 bits, 9), the sib-Type (5 bits), then the SIB bits
std::vector<uint8_t> block(int type, const Bits& sib) {
    Bits b;
    b.put(0, 11); b.put(9, 4); b.put((uint32_t)type, 5);
    b.v.insert(b.v.end(), sib.v.begin(), sib.v.end());
    b.v.resize(246, 0);
    return b.v;
}
}  // namespace

int main() {
    setvbuf(stdout, nullptr, _IOLBF, 0);

    {   // SysInfoType3: sib4indicator (1 bit, no extension marker first), cellIdentity BIT STRING (SIZE(28)), then the rest (not read)
        Bits s;
        s.put(0, 1);            // sib4indicator = FALSE
        s.put(0x1234567, 28);   // cellIdentity
        s.put(0, 40);           // cellSelectReselectInfo, cellAccessRestriction: not read here
        umts::BchParser p;
        p.feed(block(3, s).data());
        CHECK(p.info().haveSib3, "SIB 3 not read");
        CHECK(p.info().cellIdentity == 0x1234567u, "SIB 3 cell identity %x, want 1234567", (unsigned)p.info().cellIdentity);
    }

    {   // SysInfoType1, unaligned PER: presence flags of 3 OPTIONAL fields (000), cn-CommonGSM-MAP-NAS-SysInfo (3-bit length minus 1, octets),
        // cn-DomainSysInfoList (2-bit count minus 1, entries of: CN-DomainIdentity 1 bit, cn-Type CHOICE index 1 bit, NAS or ANSI-41 bits, DRX 2 bits)
        Bits s;
        s.put(0, 3);                                   // presence: ue-ConnTimersAndConstants, ue-IdleTimersAndConstants, v3a0NonCriticalExtensions
        s.put(1, 3); s.put(0x41, 8); s.put(0x7F, 8);   // cn-CommonGSM-MAP-NAS-SysInfo: 2 octets
        s.put(1, 2);                                   // cn-DomainSysInfoList: 2 entries
        s.put(0, 1); s.put(0, 1); s.put(2, 3);         // entry 1: cs-domain, gsm-MAP, NAS of 3 octets
        s.put(0x0A, 8); s.put(0x1B, 8); s.put(0x2C, 8);
        s.put(0, 2);                                   // cn-DRX-CycleLengthCoeff 6
        s.put(1, 1); s.put(1, 1); s.put(15, 11);       // entry 2: ps-domain, ansi-41, BIT STRING of 16 bits
        s.put(0xA5, 8); s.put(0x5A, 8);
        s.put(3, 2);                                   // cn-DRX-CycleLengthCoeff 9
        s.put(0, 40);
        umts::BchParser p;
        p.feed(block(1, s).data());
        const auto& i = p.info();
        CHECK(i.haveSib1, "SIB 1 not read");
        CHECK(i.cnDomains.size() == 2, "%zu CN domains, want 2", i.cnDomains.size());
        if (i.cnDomains.size() == 2) {
            const auto& a = i.cnDomains[0];
            const auto& b = i.cnDomains[1];
            CHECK(!a.ps && !a.ansi41 && a.drxCoeff == 6, "domain 1: ps %d ansi41 %d drx %d", a.ps, a.ansi41, a.drxCoeff);
            CHECK(a.nas == std::vector<uint8_t>({0x0A, 0x1B, 0x2C}), "domain 1 NAS octets wrong");
            CHECK(b.ps && b.ansi41 && b.drxCoeff == 9, "domain 2: ps %d ansi41 %d drx %d", b.ps, b.ansi41, b.drxCoeff);
            const std::string t = umts::cnDomainsText(i.cnDomains);
            CHECK(t == "CS DRX 6, NAS 0a1b2c; PS DRX 9, ANSI-41", "text \"%s\"", t.c_str());
        }
    }

    // the further SIBs: built with the test-signal builders and read back. SIB 11 is long enough to come in several segments.
    {
        umts::BchParser p;
        p.feed(umts::bchMakeSib1(0x1A2B, 10, 77).data());
        const auto& i = p.info();
        CHECK(i.haveSib1 && i.lac == 0x1A2B && i.t3212DeciHours == 10 && i.rac == 77, "SIB 1 lac %d t3212 %d rac %d", i.lac, i.t3212DeciHours, i.rac);
    }
    {
        umts::BchParser p;
        p.feed(umts::bchMakeSib3Full(0x0ABCDEF, true, true, -18, -110).data());
        const auto& i = p.info();
        CHECK(i.haveSib3 && i.cellIdentity == 0x0ABCDEFu, "SIB 3 cell identity");
        CHECK(i.haveCellSel && i.qQualMinDb == -18 && i.qRxLevMinDbm == -110, "SIB 3 selection %d dB %d dBm", i.qQualMinDb, i.qRxLevMinDbm);
        CHECK(i.haveCellAccess && i.cellBarred && i.cellReserved, "SIB 3 access: barred %d reserved %d", i.cellBarred, i.cellReserved);
        umts::BchParser q;
        q.feed(umts::bchMakeSib3Full(5, false, false, -12, -102).data());
        CHECK(q.info().haveCellAccess && !q.info().cellBarred && !q.info().cellReserved, "SIB 3 open cell read as barred or reserved");
    }
    {
        umts::BchParser p; p.feed(umts::bchMakeSib5(-4, -7, 0, 3).data());
        const auto& i = p.info();
        CHECK(i.haveSib5 && i.pichPowerOffsetDb == -4 && i.aichPowerOffsetDb == -7 && i.nSccpch == 3 && i.nPrach == -1, "SIB 5 pich %d aich %d scc %d", i.pichPowerOffsetDb, i.aichPowerOffsetDb, i.nSccpch);
        umts::BchParser q; q.feed(umts::bchMakeSib5(5, 5, 2, 0).data());
        CHECK(q.info().haveSib5 && q.info().nPrach == 2 && q.info().nSccpch == -1, "SIB 5 with a PRACH list");
    }
    {
        umts::BchParser p; p.feed(umts::bchMakeSib7(-92).data());
        CHECK(p.info().haveSib7 && p.info().ulInterferenceDbm == -92, "SIB 7 uplink interference %d", p.info().ulInterferenceDbm);
    }
    {
        std::vector<umts::Neighbour> n;
        for (int k = 0; k < 20; k++) { umts::Neighbour x; x.kind = umts::Neighbour::Intra; x.psc = 3 + 25 * k; n.push_back(x); }
        { umts::Neighbour x; x.kind = umts::Neighbour::Inter; x.uarfcn = 10838; x.psc = 311; n.push_back(x); }
        { umts::Neighbour x; x.kind = umts::Neighbour::Inter; x.uarfcn = 2938; x.psc = 511; n.push_back(x); }
        { umts::Neighbour x; x.kind = umts::Neighbour::Gsm; x.arfcn = 62; x.ncc = 5; x.bcc = 2; n.push_back(x); }
        { umts::Neighbour x; x.kind = umts::Neighbour::Gsm; x.arfcn = 810; x.ncc = 0; x.bcc = 7; x.dcs1900 = true; n.push_back(x); }
        const auto blocks = umts::bchMakeSib11(n, 8);
        CHECK(blocks.size() >= 2, "SIB 11 fits one block (%zu), the test wants segments", blocks.size());
        umts::BchParser p;
        for (size_t b = 0; b + 1 < blocks.size(); b++) { p.feed(blocks[b].data()); CHECK(!p.info().haveSib11, "SIB 11 read before its last segment"); }
        p.feed(blocks.back().data());
        const auto& i = p.info();
        CHECK(i.haveSib11 && i.neighbours.size() == n.size(), "SIB 11: %zu neighbours, want %zu", i.neighbours.size(), n.size());
        if (i.neighbours.size() == n.size()) {
            for (size_t k = 0; k < n.size(); k++) {
                const auto &a = i.neighbours[k], &b = n[k];
                CHECK(a.kind == b.kind && a.psc == b.psc && a.uarfcn == b.uarfcn && a.arfcn == b.arfcn && a.ncc == b.ncc && a.bcc == b.bcc && a.dcs1900 == b.dcs1900, "SIB 11 neighbour %zu differs", k);
            }
            const std::string t = umts::bchNeighboursText(i);
            CHECK(t.find("3G other channel 10838, code 311") != std::string::npos && t.find("2G channel 810 (1900), BSIC 07") != std::string::npos, "neighbour text \"%s\"", t.c_str());
        }
        // a missing middle segment must not give a half list
        if (blocks.size() >= 3) { umts::BchParser q; q.feed(blocks[0].data()); q.feed(blocks.back().data()); CHECK(!q.info().haveSib11, "SIB 11 read with a segment missing"); }
        // a short single-block SIB 11
        umts::Neighbour one; one.psc = 99;
        umts::BchParser r; for (const auto& b : umts::bchMakeSib11({one})) r.feed(b.data());
        CHECK(r.info().haveSib11 && r.info().neighbours.size() == 1 && r.info().neighbours[0].psc == 99, "single block SIB 11");
    }
    {
        umts::PlmnId a; a.mcc = 424; a.mnc = 2; a.mncDigits = 2;
        umts::PlmnId b; b.mnc = 3; b.mncDigits = 2;
        umts::PlmnId c; c.mcc = 310; c.mnc = 410; c.mncDigits = 3;
        umts::BchParser p;
        for (const auto& k : umts::bchMakeSib18({a, b}, {c})) p.feed(k.data());
        const auto& i = p.info();
        CHECK(i.haveSib18 && i.idlePlmns.size() == 2 && i.connectedPlmns.size() == 1, "SIB 18 lists");
        if (i.idlePlmns.size() == 2 && i.connectedPlmns.size() == 1) {
            CHECK(i.idlePlmns[0].mcc == 424 && i.idlePlmns[0].mnc == 2 && i.idlePlmns[1].mcc == -1 && i.idlePlmns[1].mnc == 3, "SIB 18 idle PLMNs");
            CHECK(i.connectedPlmns[0].mcc == 310 && i.connectedPlmns[0].mnc == 410 && i.connectedPlmns[0].mncDigits == 3, "SIB 18 connected PLMN");
        }
    }
    {
        umts::EutraFreq f1; f1.earfcn = 1300; f1.priority = 6; f1.qRxLevMinDbm = -62; f1.threshHigh = 12; f1.threshLow = 8;
        umts::EutraFreq f2; f2.earfcn = 6400; f2.priority = 3; f2.qRxLevMinDbm = -40; f2.threshHigh = 4; f2.threshLow = 2; f2.bandwidthIx = 4;
        umts::BchParser p;
        for (const auto& k : umts::bchMakeSib19(4, {f1, f2})) p.feed(k.data());
        const auto& i = p.info();
        CHECK(i.haveSib19 && i.utraPriority == 4 && i.eutra.size() == 2, "SIB 19 lists");
        if (i.eutra.size() == 2)
            CHECK(i.eutra[0].earfcn == 1300 && i.eutra[0].priority == 6 && i.eutra[0].qRxLevMinDbm == -62 && i.eutra[0].threshHigh == 12 && i.eutra[0].threshLow == 8 && i.eutra[0].bandwidthIx == -1 &&
                  i.eutra[1].earfcn == 6400 && i.eutra[1].bandwidthIx == 4 && i.eutra[1].qRxLevMinDbm == -40, "SIB 19 E-UTRA entries");
    }
    {   // an IE that cannot be skipped ends the SIB cleanly: SIB 3 with mappingInfo present gives the cell identity and nothing invented after it
        Bits s; s.put(0, 1); s.put(0x155, 28); s.put(1, 1); s.put(0xFFFFFF, 24);
        umts::BchParser p; p.feed(block(3, s).data());
        CHECK(p.info().haveSib3 && !p.info().haveCellSel && !p.info().haveCellAccess, "SIB 3 with mappingInfo gave selection or access data");
    }

    printf(fails ? "test_umts_bch_sib: %d FAILED\n" : "test_umts_bch_sib: all passed\n", fails);
    return fails ? 1 : 0;
}
