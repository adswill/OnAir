// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Bookmarks (the star at the top bar and the list beside the waterfall): the logic without any UI, so a test can drive it. A bookmark is a
// Memory of the bank; the star stores or removes the one at the current frequency and mode, the list filters them by group.
#pragma once
#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>
#include "dect2/channels/memory_bank.h"

namespace bookmarks {

constexpr const char* kGroup = "Bookmarks";   // the group a star press files the bookmark under

// the name a one-press bookmark gets: the station name when the mode knows one, else the band name, else "<mode> <MHz> MHz"
inline std::string quickName(const std::string& station, const std::string& band, const std::string& mode, uint64_t freqHz) {
    if (!station.empty()) return station;
    if (!band.empty()) return band;
    std::string n = mode.empty() ? std::string() : mode + " ";
    return n + dect2::memoryFreqMhzText(freqHz) + " MHz";
}

// the bookmark at this frequency and mode, or null
inline const dect2::Memory* find(const dect2::MemoryBank& b, uint64_t freqHz, const std::string& mode) { return b.findDuplicate(freqHz, mode); }

struct Toggle { bool added = false, changed = false; uint64_t id = 0; };

// The star: nothing stored at the captured frequency and mode -> store it (named as quickName says, group kGroup); stored -> remove it.
// `captured` is what memoryCapture gave (frequency, mode, filter, settings); its name is replaced.
inline Toggle toggle(dect2::MemoryBank& b, dect2::Memory captured, const std::string& station, const std::string& band, int64_t now = 0) {
    Toggle t;
    if (captured.freqHz == 0) return t;
    if (const dect2::Memory* have = find(b, captured.freqHz, captured.mode)) {
        t.id = have->id;
        t.changed = b.remove(have->id);
        return t;
    }
    captured.name = quickName(station, band, captured.mode, captured.freqHz);
    if (captured.group.empty()) captured.group = kGroup;
    const dect2::MemoryAddResult r = b.add(std::move(captured), dect2::DupPolicy::Keep, now);
    t.added = r.what == dect2::MemoryAdd::Added;
    t.changed = t.added;
    t.id = r.id;
    return t;
}

// the list: indexes into b.all() for the group chip chosen ("" = every group), favourites first
inline std::vector<size_t> list(const dect2::MemoryBank& b, const std::string& group) {
    dect2::MemoryQuery q;
    q.group = group;
    return b.view(q, dect2::MemorySort::Manual, false, true);
}

// the chips: "" (All) first, then every group in order of first use
inline std::vector<std::string> chips(const dect2::MemoryBank& b) {
    std::vector<std::string> c{std::string()};
    for (const std::string& g : b.groups()) c.push_back(g);
    return c;
}

// a chosen group that no longer exists falls back to All
inline std::string validGroup(const dect2::MemoryBank& b, const std::string& group) {
    if (group.empty()) return group;
    const std::vector<std::string> g = b.groups();
    return std::find(g.begin(), g.end(), group) != g.end() ? group : std::string();
}

// "lock out of scan" is the memory's scan flag turned off (a bookmark stored by the star starts outside the scan)
inline bool setScan(dect2::MemoryBank& b, uint64_t id, bool in) {
    const dect2::Memory* m = b.find(id);
    if (!m) return false;
    dect2::Memory c = *m;
    c.scan = in;
    return b.update(id, c);
}

// the drawer opens on its Memory tab when there are memories
inline bool memoryTabFirst(const dect2::MemoryBank& b) { return !b.empty(); }

}  // namespace bookmarks
