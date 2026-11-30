// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// See dmr_trunk.h.
#include "dect2/dmr/dmr_trunk.h"
#include <cstdio>

namespace dect2 {

using dmr::Csbk;

namespace {
constexpr int kOpAloha = 0x19, kOpTvGrant = 0x30, kOpPvGrant = 0x31, kOpBtvGrant = 0x32;   // ETSI TS 102 361-4 (the opcodes DmrOpcodes defaults to)

// bits of the 12 byte block: opcode, fid, then the 8 data bytes (the numbering of the public descriptions: bit 16 is the first data bit)
unsigned bitsAt(const Csbk& c, int from, int n) {
    unsigned v = 0;
    for (int i = 0; i < n; i++) {
        const int b = from + i, byte = b >> 3;
        const unsigned x = byte == 0 ? (unsigned)c.opcode : byte == 1 ? (unsigned)c.fid : (byte - 2 < 8 ? c.data[byte - 2] : 0u);
        v = v << 1 | ((x >> (7 - (b & 7))) & 1);
    }
    return v;
}

void setType(DmrTrunkState& st, int t, double now) {
    // a stronger label sticks: Linked Capacity Plus and Capacity Max are refinements of what was seen first
    if (st.type == kTrunkNone || st.type == kTrunkTierIII || t >= kTrunkLinkedCapPlus || st.type == t) st.type = t;
    st.lastSec = now;
}

void addGrant(DmrTrunkState& st, const DmrTrunkGrant& g) {
    st.grants.insert(st.grants.begin(), g);
    if (st.grants.size() > 32) st.grants.resize(32);
}
} // namespace

const char* dmrTrunkTypeName(int t) {
    switch (t) {
    case kTrunkTierIII: return "DMR Tier III";
    case kTrunkCapPlus: return "Capacity Plus";
    case kTrunkLinkedCapPlus: return "Linked Capacity Plus";
    case kTrunkConnectPlus: return "Connect Plus";
    case kTrunkCapMax: return "Capacity Max";
    case kTrunkXpt: return "Hytera XPT";
    default: return "";
    }
}

void dmrTrunkNoteXpt(DmrTrunkState& st, double now) { st.type = kTrunkXpt; st.lastSec = now; }

bool dmrTrunkFeed(const Csbk& c, double now, DmrTrunkState& st, dmr::CapPlus& cap) {
    if (c.fid == 0x10 && (c.opcode == 0x3A || c.opcode == 0x3B || c.opcode == 0x3E)) {   // Capacity Plus
        setType(st, kTrunkCapPlus, now);
        if (c.opcode == 0x3A) { st.rest = c.data[0] & 0x0F; return true; }   // control block: rest channel in the same place as the channel status
        if (c.opcode == 0x3B) {          // adjacent sites: up to six, high nibble the site number, low nibble its rest channel
            for (int i = 0; i < 6; i++) {
                const int site = c.data[2 + i] >> 4, rest = c.data[2 + i] & 15;
                if (!site) continue;
                bool found = false;
                for (auto& a : st.adjacent) if (a.site == site) { a.rest = rest; a.lastSec = now; found = true; }
                if (!found && st.adjacent.size() < 16) st.adjacent.push_back({site, rest, now});
            }
            if (!st.adjacent.empty()) st.type = kTrunkLinkedCapPlus;   // a multi-site (linked) system announces its neighbours
            return true;
        }
        std::vector<dmr::CapPlusGrant> gs; int rest = 0;
        if (cap.feed(c.data, gs, rest)) {
            st.rest = rest;
            st.active.clear();
            for (const auto& g : gs) {
                st.active.push_back({g.lsn, g.tg});
                DmrTrunkGrant t; t.channel = g.lsn; t.slot = (g.lsn - 1) & 1; t.tg = g.tg; t.sec = now;
                addGrant(st, t);
            }
        }
        return true;
    }
    if (c.fid == 0x06 && (c.opcode == 0x01 || c.opcode == 0x03 || c.opcode == 0x06 || c.opcode == 0x0C)) {   // Connect Plus
        setType(st, kTrunkConnectPlus, now);
        dmr::ConPlus p;
        if (!dmr::conPlusParse(c.opcode, c.data, p)) return true;
        if (c.opcode == 0x03 || c.opcode == 0x06) {
            DmrTrunkGrant t; t.channel = p.lcn; t.slot = p.slot; t.tg = (int)p.dst; t.src = (int)p.src; t.sec = now;
            addGrant(st, t);
        }
        return true;
    }
    if (c.fid != 0 && c.fid != 0x10) return false;
    const bool max = c.fid == 0x10;
    if (c.opcode == kOpAloha) {          // C_ALOHA: system parameters
        const int model = (int)bitsAt(c, 40, 2);
        static const int netBits[4] = {9, 7, 4, 2}, siteBits[4] = {3, 5, 8, 10};
        st.model = model;
        st.net = (int)bitsAt(c, 42, netBits[model]);
        st.site = (int)bitsAt(c, 42 + netBits[model], siteBits[model]);
        st.sysCode = (int)bitsAt(c, 40, 14);
        st.category = (int)bitsAt(c, 54, 2);
        setType(st, max ? kTrunkCapMax : kTrunkTierIII, now);
        return true;
    }
    if (c.opcode == kOpTvGrant || c.opcode == kOpPvGrant || c.opcode == kOpBtvGrant) {
        DmrTrunkGrant t;
        t.channel = ((c.data[0] & 0x0F) << 8) | c.data[1]; t.slot = (c.data[0] >> 4) & 1;
        t.tg = (int)dmr::be24(c.data + 2); t.src = (int)dmr::be24(c.data + 5); t.group = c.opcode != kOpPvGrant; t.sec = now;
        addGrant(st, t);
        setType(st, max ? kTrunkCapMax : kTrunkTierIII, now);
        return true;
    }
    return false;
}

std::string dmrTrunkSummary(const DmrTrunkState& st) {
    if (!st.type) return "";
    char b[160];
    int n = snprintf(b, sizeof b, "%s", dmrTrunkTypeName(st.type));
    if (st.net >= 0 && n < 120) n += snprintf(b + n, sizeof b - n, "  net %d site %d", st.net, st.site);
    if (st.rest >= 0 && n < 120) snprintf(b + n, sizeof b - n, "  rest channel %d", st.rest);
    return b;
}

} // namespace dect2
