// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// GSM / GSM-R broadcast information: the access flags (ACS, NECI) of SI3 read back from a frame, and the raw octets kept for the system
// information types whose contents are not decoded (SI13, SI2ter, SI2quater). Hand-built frames, no signal.
#include "dect2/gsmr/gsmr_si.h"
using namespace dect2::gsmr;
#include "../common/test_util.h"

int main() {
    // SI3 access flags: encoded from the cell selection fields and read back by the parser
    {
        Si3 s; s.lai = Lai{262, 10, 2, 0x1234};
        s.acs = true; s.neci = false;
        Bcch b;
        CHECK(parseBcch(encodeSi3(s).data(), b) && b.hasSi3 && b.si3.acs && !b.si3.neci, "SI3 ACS set, NECI not set");
        s.acs = false; s.neci = true;
        CHECK(parseBcch(encodeSi3(s).data(), b) && b.hasSi3 && !b.si3.acs && b.si3.neci, "SI3 ACS not set, NECI set");
    }
    // raw octets: a hand-built frame of each type is kept as received, the contents are not decoded
    const int types[] = {kSi13, kSi2ter, kSi2quater};
    for (int type : types) {
        Frame23 f{};
        f[0] = 0x01; f[1] = 0x06; f[2] = (uint8_t)type;   // L2 pseudo length, RR discriminator, message type
        for (size_t i = 3; i < f.size(); i++) f[i] = (uint8_t)(0x10 + i);
        Bcch b;
        CHECK(parseBcch(f.data(), b) && b.ok && b.type == type, "%s parses", siName(type));
        CHECK(b.raw == f, "%s: all 23 octets kept as received", siName(type));
    }
    return testSummary("gsmr si raw");
}
