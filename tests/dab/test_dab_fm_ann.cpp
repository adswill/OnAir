// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// FM announcement support (FIG 0/27), FM announcement switching (FIG 0/28) and FIC re-direction (FIG 0/31): hand-built FIG data fields, each
// field decoded to the value it was built from. A record cut short by the end of its field is dropped whole.
#include "dect2/dab/dab_fm_ann.h"
#include <cstdio>

using namespace dect2;

static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { std::printf("FAIL line %d: ", __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); fails++; } } while (0)

int main() {
    // FIG 0/27: header (ext 27), SId 0xC201 with 2 PI codes, SId 0x0007 with none (CEI), then SId 0x0005 claiming 3 PI codes but cut short
    const uint8_t fig27[] = {27, 0xC2, 0x01, 0x02, 0x12, 0x34, 0xAB, 0xCD, 0x00, 0x07, 0x00, 0x00, 0x05, 0x03, 0x11, 0x22};
    const auto sup = parseFmSupport(fig27, sizeof fig27);
    CHECK(sup.size() == 2, "FIG 0/27: two complete records, got %zu", sup.size());
    if (sup.size() == 2) {
        CHECK(sup[0].first == 0xC201 && sup[0].second.pi.size() == 2, "FIG 0/27: SId 0xC201 with 2 PI codes");
        CHECK(sup[0].second.pi.size() == 2 && sup[0].second.pi[0] == 0x1234 && sup[0].second.pi[1] == 0xABCD, "FIG 0/27: PI codes 0x1234 0xABCD");
        CHECK(sup[1].first == 0x0007 && sup[1].second.pi.empty(), "FIG 0/27: SId 0x0007 with no PI code (CEI)");
    }
    // the Rfu nibble is not part of N: a byte 0x32 still means 2 PI codes
    const uint8_t fig27rfu[] = {27, 0x00, 0x09, 0x32, 0x00, 0x01, 0x00, 0x02};
    const auto rfu = parseFmSupport(fig27rfu, sizeof fig27rfu);
    CHECK(rfu.size() == 1 && rfu[0].second.pi.size() == 2 && rfu[0].second.pi[1] == 0x0002, "FIG 0/27: N is the low nibble");

    // FIG 0/28: header (ext 28), cluster 3 new (region 0x12, PI 0xD3C4), cluster 7 repeated (region 5, PI 0x2222)
    const uint8_t fig28[] = {28, 0x03, 0x92, 0xD3, 0xC4, 0x07, 0x05, 0x22, 0x22};
    const auto sw = parseFmSwitch(fig28, sizeof fig28);
    CHECK(sw.size() == 2, "FIG 0/28: two records, got %zu", sw.size());
    if (sw.size() == 2) {
        CHECK(sw[0].cluster == 3 && sw[0].newFlag && sw[0].region == 0x12 && sw[0].pi == 0xD3C4, "FIG 0/28: cluster 3 new, region 0x12, PI 0xD3C4");
        CHECK(sw[1].cluster == 7 && !sw[1].newFlag && sw[1].region == 5 && sw[1].pi == 0x2222, "FIG 0/28: cluster 7 repeated, region 5, PI 0x2222");
    }

    // FIG 0/31: header (ext 31), type 0 flags 0x00000005 (0/0 and 0/2), type 1 flags 0x01, type 2 flags 0x80
    const uint8_t fig31[] = {31, 0x00, 0x00, 0x00, 0x05, 0x01, 0x80};
    DabFicRedirect r;
    CHECK(parseFicRedirect(fig31, sizeof fig31, r), "FIG 0/31: 7 bytes parse");
    CHECK(r.type0 == 0x5 && r.type1 == 0x01 && r.type2 == 0x80, "FIG 0/31: flags 0x5, 0x1, 0x80");
    DabFicRedirect bad;
    CHECK(!parseFicRedirect(fig31, 6, bad), "FIG 0/31: a 6 byte field is refused");

    if (fails) { std::printf("%d failure(s)\n", fails); return 1; }
    std::printf("dab_fm_ann: all checks passed\n");
    return 0;
}
