// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// DMR trunked-system control blocks (dmr_trunk.h): blocks are built, passed through the real CSBK encoder / CRC / parser, then read.
// Layouts: ETSI TS 102 361-4 and the public descriptions listed in dmr_trunk.h; no real system was heard.
#include "dect2/dmr/dmr_trunk.h"
#include <cstdio>
#include <cstring>
using namespace dect2;
#include "../common/test_util.h"

using dmr::Csbk;
static Csbk viaAir(Csbk c) {   // encode to 96 bits with CRC and parse back
    dmr::Bits info;
    dmr::csbkInfo(c, info);
    Csbk o;
    if (!dmr::csbkParse(info, o)) o.opcode = -1;
    return o;
}

static Csbk aloha(int fid, int model, int net, int site, int par) {
    Csbk c; c.opcode = 0x19; c.fid = fid;
    static const int nb[4] = {9, 7, 4, 2}, sb[4] = {3, 5, 8, 10};
    unsigned bits = (unsigned)model << 12 | (unsigned)net << sb[model] | (unsigned)site;   // 14 bits
    unsigned v = bits << 2 | (unsigned)par;                                                // 16 bits at PDU bit 40
    (void)nb;
    c.data[3] = (uint8_t)(v >> 8); c.data[4] = (uint8_t)v;
    return viaAir(c);
}

int main() {
    DmrTrunkState st; dmr::CapPlus cap;
    // Capacity Plus channel status: rest channel 4, LSN 1 carries group 5, LSN 3 group 9
    Csbk c; c.opcode = 0x3E; c.fid = 0x10; c.data[0] = 3 << 6 | 4; c.data[1] = 0xA0; c.data[2] = 5; c.data[3] = 9;
    c = viaAir(c);
    CHECK(dmrTrunkFeed(c, 1.0, st, cap), "cap+ block taken");
    CHECK(st.type == kTrunkCapPlus && st.rest == 4 && st.active.size() == 2 && st.active[1].lsn == 3 && st.active[1].tg == 9, "cap+ rest %d active %zu", st.rest, st.active.size());
    CHECK(st.grants.size() == 2 && st.grants[0].tg == 9, "cap+ talkgroup activity");
    // Capacity Plus control block: rest channel only
    Csbk k; k.opcode = 0x3A; k.fid = 0x10; k.data[0] = 3 << 6 | 7;
    CHECK(dmrTrunkFeed(viaAir(k), 2.0, st, cap) && st.rest == 7, "cap+ control rest");
    // Adjacent sites turn it into Linked Capacity Plus
    Csbk a; a.opcode = 0x3B; a.fid = 0x10; a.data[2] = 0x25; a.data[3] = 0x31;
    CHECK(dmrTrunkFeed(viaAir(a), 3.0, st, cap) && st.type == kTrunkLinkedCapPlus && st.adjacent.size() == 2, "linked cap+");
    CHECK(st.adjacent.size() == 2 && st.adjacent[0].site == 2 && st.adjacent[0].rest == 5 && st.adjacent[1].site == 3 && st.adjacent[1].rest == 1, "adjacent site layout");
    CHECK(std::string(dmrTrunkTypeName(st.type)) == "Linked Capacity Plus", "type name");

    // Connect Plus voice grant (sample bytes: source 113114, target 1216, LCN 2, slot 1)
    DmrTrunkState cp; Csbk q; q.opcode = 0x03; q.fid = 0x06;
    const uint8_t gb[8] = {0x01, 0xB9, 0xDA, 0x00, 0x04, 0xC0, 0x28, 0x02};
    memcpy(q.data, gb, 8);
    CHECK(dmrTrunkFeed(viaAir(q), 1.0, cp, cap) && cp.type == kTrunkConnectPlus, "connect+ detected");
    CHECK(cp.grants.size() == 1 && cp.grants[0].src == 113114 && cp.grants[0].tg == 1216 && cp.grants[0].channel == 2 && cp.grants[0].slot == 1, "connect+ grant fields");

    // Tier III: C_ALOHA, large model, net 5 site 77, category AB; then a talkgroup grant on channel 0x123, slot 2
    DmrTrunkState t3;
    CHECK(dmrTrunkFeed(aloha(0, 2, 5, 77, 3), 1.0, t3, cap), "aloha taken");
    CHECK(t3.type == kTrunkTierIII && t3.model == 2 && t3.net == 5 && t3.site == 77 && t3.category == 3, "tier III ids: type %d net %d site %d", t3.type, t3.net, t3.site);
    Csbk tv; tv.opcode = 0x30; tv.fid = 0; tv.data[0] = 0x10 | 0x01; tv.data[1] = 0x23; dmr::putBe24(tv.data + 2, 4001); dmr::putBe24(tv.data + 5, 99);
    CHECK(dmrTrunkFeed(viaAir(tv), 2.0, t3, cap) && t3.grants.size() == 1, "grant taken");
    CHECK(t3.grants[0].channel == 0x123 && t3.grants[0].slot == 1 && t3.grants[0].tg == 4001 && t3.grants[0].src == 99 && t3.grants[0].group, "grant fields");

    // Capacity Max: the same C_ALOHA with manufacturer id 0x10, a huge model
    DmrTrunkState mx;
    CHECK(dmrTrunkFeed(aloha(0x10, 3, 2, 600, 1), 1.0, mx, cap), "capmax aloha");
    CHECK(mx.type == kTrunkCapMax && mx.model == 3 && mx.net == 2 && mx.site == 600 && mx.category == 1, "capmax ids: type %d net %d site %d", mx.type, mx.net, mx.site);
    // another manufacturer is not ours
    Csbk other; other.opcode = 0x19; other.fid = 0x68;
    CHECK(!dmrTrunkFeed(other, 0, mx, cap), "other manufacturer ignored");
    // Hytera XPT label
    DmrTrunkState hx; dmrTrunkNoteXpt(hx, 1.0);
    CHECK(hx.type == kTrunkXpt && std::string(dmrTrunkSummary(hx)) == "Hytera XPT", "xpt label");
    return testSummary("dmr_trunk");
}
