// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/scan/scan_lists.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>

namespace dect2::scan {
namespace {
std::string lower(std::string s) { for (char& c : s) c = (char)std::tolower((unsigned char)c); return s; }
std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t"), b = s.find_last_not_of(" \t");
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}
}  // namespace

bool hasTag(const std::string& tags, const std::string& tag) {
    const std::string want = lower(trim(tag));
    if (want.empty()) return false;
    size_t p = 0;
    while (p <= tags.size()) {
        size_t c = tags.find(',', p);
        if (c == std::string::npos) c = tags.size();
        if (lower(trim(tags.substr(p, c - p))) == want) return true;
        p = c + 1;
    }
    return false;
}

std::vector<std::string> memoryTags(const std::vector<Memory>& mems) {
    std::vector<std::string> out;
    for (const Memory& m : mems) {
        size_t p = 0;
        while (p <= m.tags.size()) {
            size_t c = m.tags.find(',', p);
            if (c == std::string::npos) c = m.tags.size();
            const std::string t = trim(m.tags.substr(p, c - p));
            if (!t.empty() && std::none_of(out.begin(), out.end(), [&](const std::string& o) { return lower(o) == lower(t); })) out.push_back(t);
            p = c + 1;
        }
    }
    std::sort(out.begin(), out.end(), [](const std::string& a, const std::string& b) { return lower(a) < lower(b); });
    return out;
}

std::vector<ListItem> memoryItems(const std::vector<Memory>& mems, const std::string& tag) {
    std::vector<ListItem> out;
    for (const Memory& m : mems) {
        if (m.freqHz == 0) continue;
        if (!tag.empty() && !hasTag(m.tags, tag)) continue;
        ListItem it;
        it.freqHz = it.loHz = it.hiHz = (double)m.freqHz;
        it.mode = m.mode; it.name = m.name;
        out.push_back(it);
    }
    return out;
}

std::vector<ListItem> bandRanges(const std::vector<bandplan::Plan>& plans, const std::string& country, const std::string& service) {
    std::vector<ListItem> out;
    const std::string want = lower(trim(country));
    for (const bandplan::Plan& p : plans) {
        const bool here = std::any_of(p.countries.begin(), p.countries.end(), [&](const std::string& c) { return lower(c) == want; });
        if (!here) continue;
        for (const bandplan::Band& b : p.bands) {
            if (!service.empty() && b.service != service) continue;
            if (b.endHz <= b.startHz) continue;
            ListItem it;
            it.loHz = b.startHz; it.hiHz = b.endHz; it.freqHz = (b.startHz + b.endHz) / 2;
            it.mode = b.modes.empty() ? std::string() : b.modes.front();
            it.name = b.name;
            out.push_back(it);
        }
    }
    return out;
}

std::vector<ListItem> mergeLists(const std::vector<ListItem>& a, const std::vector<ListItem>& b) {
    std::vector<ListItem> out;
    // one rule for both inputs: a point is dropped when the list already holds it, duplicates inside `a` included
    auto add = [&](const ListItem& it) {
        const bool dup = !it.range() && std::any_of(out.begin(), out.end(), [&](const ListItem& o) {
            return !o.range() && std::fabs(o.freqHz - it.freqHz) < 1.0 && o.mode == it.mode;
        });
        if (!dup) out.push_back(it);
    };
    for (const ListItem& it : a) add(it);
    for (const ListItem& it : b) add(it);
    return out;
}

std::vector<fastscan::FreqRange> huntRanges(const std::vector<ListItem>& items, double bwHz) {
    std::vector<fastscan::FreqRange> out;
    const double half = std::max(bwHz, 25e3) / 2;
    for (const ListItem& it : items) {
        if (it.range()) out.push_back({it.loHz, it.hiHz});
        else if (it.freqHz > 0) out.push_back({it.freqHz - half, it.freqHz + half});
    }
    return out;
}

std::vector<LockRow> lockRows(const LockoutBook& book, double now) {
    std::vector<LockRow> out;
    for (const auto& [f, rec] : book.records()) {
        if (!book.isLocked(f, now)) continue;
        LockRow r;
        r.freqHz = f;
        r.kind = book.kind(f, now);
        const double until = book.nextRecheck(f, now);
        r.secondsLeft = std::isinf(until) ? std::numeric_limits<double>::infinity() : until - now;
        out.push_back(r);
    }
    return out;
}

}  // namespace dect2::scan
