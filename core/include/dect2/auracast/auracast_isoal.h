// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Isochronous Adaptation Layer of a BIS (Core spec vol 6 part G): the payloads of a BIS PDU stream, numbered by bisPayloadCounter, become
// SDUs again. Unframed: fragments (LLID 01 start / continuation, LLID 00 end or complete SDU), BN / (ISO_Interval / SDU_Interval) payloads
// per SDU, padding after the end. Framed: segmentation headers (SC, CMPLT, length) with a 3 octet Time_Offset before each new SDU.
// The builders are what the test signal sends; the reassembler is what the receiver runs.
#pragma once
#include <cstdint>
#include <map>
#include <vector>

namespace dect2 {
namespace auracast {

struct BisPayload { uint8_t llid = 1; std::vector<uint8_t> data; };     // one BIS Data PDU's header LLID and payload

struct IsoSdu {
    uint64_t index = 0;          // unframed: payload counter of its first fragment / fragments per SDU; framed: the SDU's number counted from the first one seen
    uint64_t counter = 0;        // bisPayloadCounter of the PDU it started in
    int timeOffsetUs = -1;       // framed only (Time_Offset of the SDU), -1 for unframed
    std::vector<uint8_t> data;
};

// Unframed: the SDU split into n payloads of at most maxPdu octets (the minimum number, then empty LLID 01 padding up to n). Returns false when it needs more than n.
bool isoalFragment(const std::vector<uint8_t>& sdu, int maxPdu, int n, std::vector<BisPayload>& out);
// Framed: the SDUs (with their Time_Offsets) of one burst packed into n payloads of at most maxPdu octets, segments split as needed. Returns false when they do not fit.
bool isoalSegment(const std::vector<std::vector<uint8_t>>& sdus, const std::vector<uint32_t>& timeOffsetUs, int maxPdu, int n, std::vector<BisPayload>& out);

class IsoalReassembler {
public:
    // unframed: fragsPerSdu = BN / (ISO_Interval / SDU_Interval); framed: unused. sdusPerEvent only labels framed SDUs.
    void configure(bool framed, int fragsPerSdu);
    void start(uint64_t firstCounter);                                   // payloads below this are never expected (the BIG was joined here)
    bool push(uint64_t counter, uint8_t llid, const uint8_t* d, size_t n);   // false for a duplicate or one already finalised
    // Every payload below upTo is final (a missing one stays missing): SDUs are appended to out. Returns the number of SDUs lost in the range.
    int finalize(uint64_t upTo, std::vector<IsoSdu>& out);
    uint64_t next() const { return next_; }
    bool started() const { return started_; }
private:
    bool framed_ = false; int frag_ = 1;
    bool started_ = false; uint64_t next_ = 0;
    std::map<uint64_t, BisPayload> pend_;
    // framed state
    std::vector<uint8_t> buf_; bool inSdu_ = false; uint64_t startCtr_ = 0; int tofs_ = 0; uint64_t sduNo_ = 0;
};

} // namespace auracast
} // namespace dect2
