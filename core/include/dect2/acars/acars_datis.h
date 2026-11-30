// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// D-ATIS replies (4.9): the ATIS uplink text of ACARS, VDL2 and HFDL messages ("KJFK ARR ATIS INFO C 1453Z", "EGLL DEP ATIS B", or a combined
// "EDDF ATIS INFO H 0950Z"), with the airport, arrival / departure / combined type, the information letter, the issue time and the whole body.
// A body sent in several blocks is joined in arrival order until the closing "YOU HAVE INFORMATION <letter>" phrase or the block limit.
// Newest per airport and type is kept. Requests (no letter after ATIS) are not replies. Pure text logic, no clock.
#pragma once
#include <cstdint>
#include <map>
#include <string>

namespace dect2 {

struct DatisReport {
    std::string airport;     // ICAO location indicator
    std::string type;        // "ARR", "DEP" or "COMB"
    char letter = 0;         // information letter, A to Z
    int hhmm = -1;           // issue time (UTC) as sent, -1 when the header has none
    std::string text;        // the message text as received, blocks joined with a newline
};

// The reply in one message text: the header must be within the first few words. False for requests and for texts without an airport.
bool parseDatisHeader(const std::string& text, DatisReport& out);

// Latest D-ATIS reply per airport and type, fed block by block from each datalink source.
class DatisBook {
public:
    struct Row { DatisReport rep; int64_t heard = 0; std::string source; int blocks = 1; bool complete = false; };
    // returns true when the text was a reply header or a continuation of a reply
    bool addText(const std::string& text, int64_t heard, const std::string& source);
    const std::map<std::string, Row>& rows() const { return rows_; }
    void clear() { rows_.clear(); pending_.clear(); }
private:
    static constexpr int kMaxBlocks = 6;
    std::map<std::string, Row> rows_;          // key: airport|type
    std::map<std::string, std::string> pending_;   // source -> key of the reply still taking blocks
};

} // namespace dect2
