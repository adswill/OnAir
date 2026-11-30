// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Scan lists: the pure logic behind the Lists tab. A list is built from OnAir's memories (filtered by one tag), from the band-plan ranges
// of a country, or both merged; the lockouts of the hunt are listed with their time left; a priority channel is revisited every N seconds.
// No UI and no radio: app/scan/lists_tab.cpp draws it and hands the frequencies to the hunt (huntrun::start).
#pragma once
#include "dect2/bandplan/bandplan.h"
#include "dect2/channels/memory_bank.h"
#include "dect2/fastscan/hits.h"
#include "dect2/scan/lockout.h"
#include <cstdint>
#include <string>
#include <vector>

namespace dect2::scan {

// One line of a list: a frequency (loHz == hiHz == freqHz) or a band range (loHz < hiHz, freqHz is the centre).
struct ListItem {
    double freqHz = 0, loHz = 0, hiHz = 0;
    std::string mode, name;
    bool range() const { return hiHz > loHz; }
};

// true when the comma separated tag list holds `tag` as a whole word (case-insensitive, surrounding spaces ignored)
bool hasTag(const std::string& tags, const std::string& tag);
// the distinct tags of the memories, sorted case-insensitively
std::vector<std::string> memoryTags(const std::vector<Memory>& mems);
// the memories that carry `tag` (empty tag: every memory with a frequency), as points, in bank order
std::vector<ListItem> memoryItems(const std::vector<Memory>& mems, const std::string& tag);
// the band ranges of every plan that lists `country` (ISO code, case-insensitive); service "" = every service
std::vector<ListItem> bandRanges(const std::vector<bandplan::Plan>& plans, const std::string& country, const std::string& service = "");
// memories first, then the ranges; a point already in the list (same frequency to 1 Hz, same mode) is not added twice
std::vector<ListItem> mergeLists(const std::vector<ListItem>& a, const std::vector<ListItem>& b);
// the hunt's ranges for a list: a point becomes a window of bwHz centred on it (at least 25 kHz), a range stays as it is
std::vector<fastscan::FreqRange> huntRanges(const std::vector<ListItem>& items, double bwHz);

struct LockRow {
    int64_t freqHz = 0;
    LockKind kind = LockKind::None;
    double secondsLeft = 0;   // time to the end of a Timed or Auto lock; infinity for Perm
};
// every frequency that is locked now, in frequency order
std::vector<LockRow> lockRows(const LockoutBook& book, double now);

// The priority channel: due once every everySec seconds (0: never). configure() starts the count at `now`.
class PriorityClock {
public:
    void configure(double everySec, double now) { everySec_ = everySec > 0 ? everySec : 0; last_ = now; }
    bool due(double now) const { return everySec_ > 0 && now - last_ >= everySec_; }
    void visited(double now) { last_ = now; }
    double everySec() const { return everySec_; }
private:
    double everySec_ = 0, last_ = 0;
};

}  // namespace dect2::scan
