// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The Log tab's logic, with no ImGui: the rows it shows, read through LogSource (the session's hits now; a persistent hit log file plugs
// in behind the same interface later), the search and mode filter, the sort, and the per-frequency history with its hour-of-day counts.
// Tests: tests/scan/test_scan_logview.cpp.
#pragma once
#include "dect2/scan/session.h"
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace dect2::scan::logview {

struct LogRow {
    int64_t timeMs = 0;                 // Unix time in milliseconds
    double freqHz = 0;
    std::string mode;
    std::string proof;
    int64_t durationMs = 0;
    int radioId = -1;
    std::vector<std::string> tags;
};

// Where the rows come from.
class LogSource {
public:
    virtual ~LogSource() = default;
    virtual std::vector<LogRow> rows() const = 0;
};

// The hits of a ScanSession. A hit has no tags yet, so they stay empty here.
class SessionLogSource : public LogSource {
public:
    explicit SessionLogSource(const ScanSession& s) : s_(s) {}
    std::vector<LogRow> rows() const override {
        std::vector<LogRow> out;
        out.reserve(s_.hits.size());
        for (const Hit& h : s_.hits) out.push_back(LogRow{h.atMs, h.freqHz, h.mode, h.proof, h.durationMs, h.radioId, {}});
        return out;
    }
private:
    const ScanSession& s_;
};

struct Query {
    std::string text;   // matched ignoring case against the frequency in MHz ("461.0375"), the mode and the tags; empty: no text filter
    std::string mode;   // a mode id, matched ignoring case; empty: all modes
};

enum class SortKey { Time, Frequency };

// The frequency as the search and the list show it: "461.0375" (MHz, 4 decimals)
std::string freqText(double freqHz);
bool matches(const LogRow& r, const Query& q);
// the distinct modes of the rows, sorted, without the empty mode
std::vector<std::string> modes(const std::vector<LogRow>& v);
// the indices of the rows that pass the query, in order. Ties on the key keep the other one ascending (time, then frequency).
std::vector<int> view(const std::vector<LogRow>& v, const Query& q, SortKey key, bool descending);

// Hits within this distance are one frequency (the same as the Hunt list).
constexpr double kSameFreqHz = 4000;
// the indices of the rows at one frequency, oldest first
std::vector<int> historyAt(const std::vector<LogRow>& v, double freqHz);

using HourCounts = std::array<int, 24>;
// the local hour (0..23) of a time, given the local offset from UTC in seconds
int hourOf(int64_t timeMs, int utcOffsetSec);
// the hits per local hour of the rows listed in ix
HourCounts hourHistogram(const std::vector<LogRow>& v, const std::vector<int>& ix, int utcOffsetSec);

}  // namespace dect2::scan::logview
