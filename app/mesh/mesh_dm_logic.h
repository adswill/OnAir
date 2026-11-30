// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Direct messages for the Mesh DM view: the packets addressed to one node, grouped into one thread per node pair. Pure logic (no ImGui),
// tested by tests/app/test_mesh_dm_logic.cpp. Nothing here decrypts: the core marks a packet decrypted only with the user's own imported key.
#pragma once
#include "dect2/mesh/mesh_tel.h"
#include <algorithm>
#include <functional>
#include <string>
#include <vector>

namespace meshui {

struct DmRow {
    const dect2::MeshPacket* p = nullptr;
    std::string from, to;          // names (long name when the node is known, else its id / hash)
    std::string text;              // the message when it was decrypted and a text message with this packet id exists
    int copies = 1;                // same packet id from the same sender (retries and relays heard)
    bool acked = false;            // a routing / ack packet from the recipient back to the sender followed
};

struct DmThread {
    int protocol = 1;
    std::string a, b;              // the two endpoints (ids / hashes), a < b
    std::string nameA, nameB;
    std::vector<DmRow> rows;       // oldest first
};

inline std::string dmEndpoint(const dect2::MeshPacket& p, bool fromSide) {
    const std::string& id = fromSide ? p.from : p.to;
    if (!id.empty() && id != "^all") return id;
    return fromSide ? p.srcHash : p.dstHash;
}

// the node an id (Meshtastic "!1a2b3c4d") or one byte hash (MeshCore) stands for; null unless exactly one node matches
inline const dect2::MeshNode* dmNode(const dect2::MeshTelemetry& t, int protocol, const std::string& ep) {
    if (ep.empty()) return nullptr;
    const dect2::MeshNode* hit = nullptr;
    for (const auto& n : t.nodes) {
        if (n.protocol != protocol) continue;
        const bool m = n.id == ep || (protocol == 2 && ep.size() < n.id.size() && n.id.compare(0, ep.size(), ep) == 0);
        if (!m) continue;
        if (hit) return nullptr;
        hit = &n;
    }
    return hit;
}

inline std::string dmName(const dect2::MeshTelemetry& t, int protocol, const std::string& ep) {
    const dect2::MeshNode* n = dmNode(t, protocol, ep);
    if (n && !n->longName.empty()) return n->longName;
    if (n && !n->shortName.empty()) return n->shortName;
    return ep.empty() ? "?" : ep;
}

// "decrypted" / "encrypted for <node>", then " + acked"
inline std::string dmStatus(const dect2::MeshTelemetry& t, const DmRow& r) {
    const dect2::MeshPacket& p = *r.p;
    std::string s = p.decrypted ? "decrypted" : "encrypted for " + dmName(t, p.protocol, dmEndpoint(p, false));
    if (r.acked) s += ", acked";
    return s;
}

inline std::vector<DmThread> dmThreads(const dect2::MeshTelemetry& t, const std::function<bool(int)>& shows) {
    std::vector<DmThread> out;
    const auto& pk = t.packets;
    for (size_t i = 0; i < pk.size(); i++) {
        const dect2::MeshPacket& p = pk[i];
        if (!p.dm || !p.crcOk || !p.parsed || !shows(p.protocol)) continue;
        const std::string f = dmEndpoint(p, true), to = dmEndpoint(p, false);
        if (f.empty() || to.empty()) continue;
        const std::string a = std::min(f, to), b = std::max(f, to);
        DmThread* th = nullptr;
        for (auto& x : out) if (x.protocol == p.protocol && x.a == a && x.b == b) th = &x;
        if (!th) { out.push_back({}); th = &out.back(); th->protocol = p.protocol; th->a = a; th->b = b; th->nameA = dmName(t, p.protocol, a); th->nameB = dmName(t, p.protocol, b); }
        if (p.packetId) {   // a copy of a packet already listed (retry, or heard through another relay)
            bool dup = false;
            for (auto& r : th->rows) if (r.p->packetId == p.packetId && dmEndpoint(*r.p, true) == f) { r.copies++; if (p.decrypted && !r.p->decrypted) r.p = &p; dup = true; break; }
            if (dup) continue;
        }
        DmRow r; r.p = &p; r.from = dmName(t, p.protocol, f); r.to = dmName(t, p.protocol, to);
        for (size_t j = i + 1; j < pk.size() && !r.acked; j++) {
            const dect2::MeshPacket& q = pk[j];
            if (q.protocol != p.protocol || !q.crcOk) continue;
            const bool ackType = q.type.find("ROUTING") != std::string::npos || q.type.find("ACK") != std::string::npos || q.type == "PATH";
            if (ackType && dmEndpoint(q, true) == to && dmEndpoint(q, false) == f) r.acked = true;
        }
        if (p.decrypted)
            for (const auto& m : t.messages) if (m.protocol == p.protocol && p.packetId && m.packetId == p.packetId) { r.text = m.text; break; }
        th->rows.push_back(std::move(r));
    }
    return out;
}

}  // namespace meshui
