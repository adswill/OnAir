// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/scan/log_view.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <set>

namespace dect2::scan::logview {
namespace {

std::string lower(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}
std::string trim(const std::string& s) {
    const size_t a = s.find_first_not_of(" \t");
    if (a == std::string::npos) return "";
    return s.substr(a, s.find_last_not_of(" \t") - a + 1);
}
bool has(const std::string& hay, const std::string& needle) { return hay.find(needle) != std::string::npos; }

}  // namespace

std::string freqText(double freqHz) {
    char b[32];
    std::snprintf(b, sizeof b, "%.4f", freqHz / 1e6);
    return b;
}

bool matches(const LogRow& r, const Query& q) {
    if (!q.mode.empty() && lower(trim(q.mode)) != lower(r.mode)) return false;
    const std::string t = lower(trim(q.text));
    if (t.empty()) return true;
    if (has(lower(freqText(r.freqHz)), t) || has(lower(r.mode), t)) return true;
    for (const std::string& tag : r.tags) if (has(lower(tag), t)) return true;
    return false;
}

std::vector<std::string> modes(const std::vector<LogRow>& v) {
    std::set<std::string> s;
    for (const LogRow& r : v) if (!r.mode.empty()) s.insert(r.mode);
    return std::vector<std::string>(s.begin(), s.end());
}

std::vector<int> view(const std::vector<LogRow>& v, const Query& q, SortKey key, bool descending) {
    std::vector<int> ix;
    for (int i = 0; i < (int)v.size(); i++) if (matches(v[i], q)) ix.push_back(i);
    auto lessBy = [key](const LogRow& x, const LogRow& y) {
        if (key == SortKey::Frequency) return x.freqHz < y.freqHz || (x.freqHz == y.freqHz && x.timeMs < y.timeMs);
        return x.timeMs < y.timeMs || (x.timeMs == y.timeMs && x.freqHz < y.freqHz);
    };
    std::stable_sort(ix.begin(), ix.end(), [&](int a, int b) { return descending ? lessBy(v[b], v[a]) : lessBy(v[a], v[b]); });
    return ix;
}

std::vector<int> historyAt(const std::vector<LogRow>& v, double freqHz) {
    std::vector<int> ix;
    for (int i = 0; i < (int)v.size(); i++) if (std::fabs(v[i].freqHz - freqHz) < kSameFreqHz) ix.push_back(i);
    std::stable_sort(ix.begin(), ix.end(), [&](int a, int b) { return v[a].timeMs < v[b].timeMs; });
    return ix;
}

int hourOf(int64_t timeMs, int utcOffsetSec) {
    const int64_t s = timeMs / 1000 + utcOffsetSec;
    return (int)(((s % 86400) + 86400) % 86400 / 3600);
}

HourCounts hourHistogram(const std::vector<LogRow>& v, const std::vector<int>& ix, int utcOffsetSec) {
    HourCounts h{};
    for (int i : ix) h[(size_t)hourOf(v[(size_t)i].timeMs, utcOffsetSec)]++;
    return h;
}

}  // namespace dect2::scan::logview
