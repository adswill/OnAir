// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Broadcast Isochronous Group building blocks (Core spec vol 6 part B 2.1.2, 4.5.8.3): the access address of each BIS derived from the BIGInfo's
// seed access address, and channel selection algorithm #2 with its subevent extension. Both are tested against the specification's sample data.
#pragma once
#include <cstdint>
#include <vector>

namespace dect2 {
namespace auracast {

// Access address of BIS n (1..31), or of the BIG Control logical link for n = 0: seed XOR a diversifier word built from D = (35 n + 42) mod 128.
uint32_t bisAccessAddress(uint32_t seedAa, int n);

// channelIdentifier = AA[31:16] XOR AA[15:0]
inline uint16_t channelIdentifier(uint32_t aa) { return (uint16_t)((aa >> 16) ^ (aa & 0xFFFF)); }

// Channel selection algorithm #2. chMap: bit n = data channel n used (0..36). counter: bits 0..15 of the event counter.
// Fills out[0..nse-1] with the channel index of subevent 1..nse (subevent 1 = the event channel). Returns false when the map has no used channel.
bool csa2Subevents(uint16_t chanId, uint64_t chMap, uint16_t counter, int nse, std::vector<int>& out);
// prn_e of the event (for tests)
uint16_t csa2PrnE(uint16_t chanId, uint16_t counter);

} // namespace auracast
} // namespace dect2
