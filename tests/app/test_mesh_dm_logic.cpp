// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The DM view's grouping (app/mesh/mesh_dm_logic.h): one thread per node pair in both directions, copies of one packet id folded into one
// row, the ack pairing, names from the node table, and "encrypted for <node>" for what the user's key could not read.
#include "../../app/mesh/mesh_dm_logic.h"
#include <cstdio>

static int failures = 0;
#define CHECK(c, ...) do { if (!(c)) { failures++; std::printf("FAIL: " __VA_ARGS__); std::printf("\n"); } } while (0)

using namespace dect2;

static MeshPacket pkt(const char* from, const char* to, uint32_t id, const char* type, bool dec) {
    MeshPacket p; p.protocol = 1; p.crcOk = true; p.parsed = true; p.dm = true; p.from = from; p.to = to; p.packetId = id; p.type = type; p.decrypted = dec;
    return p;
}

int main() {
    MeshTelemetry t;
    MeshNode a; a.id = "!000000aa"; a.longName = "Alice"; t.nodes.push_back(a);
    t.packets.push_back(pkt("!000000aa", "!000000bb", 7, "TEXT_MESSAGE_APP", true));
    t.packets.push_back(pkt("!000000aa", "!000000bb", 7, "TEXT_MESSAGE_APP", true));        // the same packet heard again (relay or retry)
    t.packets.push_back(pkt("!000000bb", "!000000aa", 8, "ROUTING_APP", false));            // the ack back
    t.packets.push_back(pkt("!000000bb", "!000000aa", 9, "TEXT_MESSAGE_APP", false));       // a reply the user's key cannot read
    t.packets.push_back(pkt("!000000cc", "!000000dd", 5, "TEXT_MESSAGE_APP", false));       // another pair
    MeshPacket bad = pkt("!000000cc", "!000000dd", 6, "TEXT_MESSAGE_APP", false); bad.crcOk = false; t.packets.push_back(bad);   // CRC error: not listed
    MeshMessage m; m.protocol = 1; m.packetId = 7; m.text = "hello"; t.messages.push_back(m);
    const auto th = meshui::dmThreads(t, [](int) { return true; });
    CHECK(th.size() == 2, "two node pairs, got %zu", th.size());
    CHECK(th[0].rows.size() == 3, "pair 1: message, ack, reply (copies folded), got %zu", th[0].rows.size());
    CHECK(th[0].rows[0].copies == 2, "the repeated packet id is one row with 2 copies");
    CHECK(th[0].rows[0].acked, "the routing packet back from the recipient is an ack");
    CHECK(th[0].rows[0].text == "hello", "the decrypted text is paired by packet id");
    CHECK(th[0].rows[0].from == "Alice", "name from the node table");
    CHECK(meshui::dmStatus(t, th[0].rows[0]) == "decrypted, acked", "status: %s", meshui::dmStatus(t, th[0].rows[0]).c_str());
    CHECK(meshui::dmStatus(t, th[0].rows[2]) == "encrypted for Alice", "status: %s", meshui::dmStatus(t, th[0].rows[2]).c_str());
    CHECK(th[1].rows.size() == 1, "the CRC error is not listed");
    const auto none = meshui::dmThreads(t, [](int) { return false; });
    CHECK(none.empty(), "the protocol filter hides everything");
    std::printf("%s (%d failures)\n", failures ? "FAILED" : "ok", failures);
    return failures ? 1 : 0;
}
