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

    printf(fails ? "test_umts_bch_sib: %d FAILED\n" : "test_umts_bch_sib: all passed\n", fails);
    return fails ? 1 : 0;
}
