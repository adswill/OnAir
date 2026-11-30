// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// RDS groups that no other view decodes: types 5 (transparent data), 6 (in-house), 7 and 13 (paging), 9 (emergency warning) and the
// payload of an open data application other than RT+, eRT and TMC (the group type it was announced with in 3A). Their layouts are not
// decoded here: the latest payload of each kind is kept as hex, so the bytes the station sends can be seen.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace dect2 {

struct RdsRaw {
    std::string group;    // "5A", "6B", "11A" ... the group type and version
    int aid = -1;         // the open data application when the group carries its payload (3A announced it), else -1
    int low = 0;          // block B bits 4-0, as sent
    uint64_t count = 0;   // groups of this kind seen
    std::string hex;      // the payload: blocks C and D ("CCCC DDDD"), or block D alone in a version B group (block C is the PI there)
};

// Keeps the latest payload per (group, aid, low). A new kind is added while there is room (24 kinds).
inline void rdsKeepRaw(std::vector<RdsRaw>& v, const std::string& group, int aid, int low, const std::string& hex) {
    for (auto& r : v)
        if (r.group == group && r.aid == aid && r.low == low) { r.count++; r.hex = hex; return; }
    if (v.size() >= 24) return;
    RdsRaw r;
    r.group = group; r.aid = aid; r.low = low; r.count = 1; r.hex = hex;
    v.push_back(r);
}

} // namespace dect2
