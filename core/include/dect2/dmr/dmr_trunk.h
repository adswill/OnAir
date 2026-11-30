// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// DMR trunked systems read from control blocks only (voice is handled as always): ETSI Tier III, Motorola Capacity Plus / Linked Capacity Plus / Connect Plus / Capacity Max,
// and the type label for Hytera XPT (its blocks are in dmr_xpt.h). The system type is detected from what is heard.
// Sources (public descriptions): ETSI TS 102 361-4 (C_ALOHA system parameters, grants); field positions of the Motorola blocks as described by DSD-FME's dmr_csbk.c
// (which credits OP25 and Eric Cottrell). Clean-room: only the layouts are used, no code. Capacity Max is signalled as Tier III blocks with manufacturer id 0x10.
#pragma once
#include "dect2/dmr/dmr_proto.h"
#include "dect2/dmr/dmr_vendor.h"
#include <cstdint>
#include <string>
#include <vector>

namespace dect2 {

enum DmrTrunkType { kTrunkNone = 0, kTrunkTierIII, kTrunkCapPlus, kTrunkLinkedCapPlus, kTrunkConnectPlus, kTrunkCapMax, kTrunkXpt };

struct DmrTrunkSite { int site = 0, rest = 0; double lastSec = 0; };         // an adjacent site and its rest channel
struct DmrTrunkActive { int lsn = 0, tg = 0; };                              // Capacity Plus: a logical slot and the group on it
struct DmrTrunkGrant { int channel = 0, slot = 0, tg = 0, src = 0; bool group = true; double sec = 0; };

struct DmrTrunkState {
    int type = kTrunkNone;       // DmrTrunkType, detected from the blocks heard
    double lastSec = -1e9;
    int net = -1, site = -1;     // Tier III / Capacity Max: network and site number from C_ALOHA (-1 when not heard)
    int model = -1;              // 0 tiny, 1 small, 2 large, 3 huge
    int category = 0;            // 1 A, 2 B, 3 AB
    int sysCode = -1;            // the 14 bit system code
    int rest = -1;               // Capacity Plus: the rest channel (logical channel number) announced by the site
    std::vector<DmrTrunkSite> adjacent;
    std::vector<DmrTrunkActive> active;    // Capacity Plus: groups on air at the last channel status
    std::vector<DmrTrunkGrant> grants;     // the newest first, at most 32
};

// One control block. True when it belonged to a trunked system (state updated). cap: the Capacity Plus multi-block accumulator, kept by the caller.
bool dmrTrunkFeed(const dmr::Csbk& c, double now, DmrTrunkState& st, dmr::CapPlus& cap);
void dmrTrunkNoteXpt(DmrTrunkState& st, double now);
const char* dmrTrunkTypeName(int type);
std::string dmrTrunkSummary(const DmrTrunkState& st);

} // namespace dect2
