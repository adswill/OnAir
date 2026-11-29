// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// "Record on decode": rules that look at every decode event (any mode), a planner that turns the matches into clip windows (seconds before the first match,
// seconds after the last one, overlapping windows merged), the oldest-first disk limit and the SigMF annotation of the matched text. No I/O here: the
// application feeds it events and a clock and does the saving (the Rewind ring), so it is all testable.
#pragma once
#include "dect2/automation/event.h"
#include <cstdint>
#include <string>
#include <vector>

namespace dect2::trigger {

enum class Kind { AnyDecode, Text, Regex, CallSign, Id };
const char* kindName(Kind k);
bool kindFromName(const std::string& s, Kind& k);

struct Rule {
    std::string id, name;
    bool enabled = true;
    Kind kind = Kind::Text;
    std::string mode;       // "" or "*": every mode; else the event's mode name (any case)
    std::string column;     // Id: the field to compare (hex, mmsi, talkgroup, capcode ...); "" tries the usual id fields. Text/Regex/CallSign: "" = every text field
    std::string pattern;    // Text: contained (any case); Regex: ECMAScript; CallSign: equal without case, spaces, dashes (a trailing * is a prefix); Id: equal
};

// Why a rule is not usable ("" = fine): an empty pattern, a bad regular expression.
std::string ruleProblem(const Rule& r);
// Does the rule match the event? `matched` = "field: value" of what matched (for the log and the SigMF comment).
bool matchEvent(const Rule& r, const automation::Event& ev, std::string& matched);

struct Settings {
    double preSec = 5, postSec = 10;   // before the first match, after the last one
    double ringSec = 0;                // how far back the Rewind ring reaches (0 = no limit known): the pre-trigger is cut to it
    double maxClipSec = 600;           // a longer run of matches is split
    int maxClips = 200;                // 0 = no limit
    uint64_t maxBytes = 0;             // 0 = no limit
};

struct Match { double time = 0; std::string rule, text; };
struct Clip {
    double start = 0, end = 0;         // Unix seconds
    std::string mode;
    double freqHz = 0;
    std::vector<Match> matches;
};

// Turns matches into clips. onMatch() opens a window [t - pre, t + post] or extends the open one (also when the new window only touches or overlaps it);
// poll(now) returns the windows that ended by `now`, oldest first. Not thread safe: the caller locks.
class Planner {
public:
    void setSettings(const Settings& s) { s_ = s; }
    const Settings& settings() const { return s_; }
    void onMatch(double t, const std::string& rule, const std::string& text, const std::string& mode, double freqHz);
    std::vector<Clip> poll(double now);
    bool open() const { return !open_.empty() || !done_.empty(); }
    double effectivePre() const;
private:
    Settings s_;
    std::vector<Clip> open_;   // at most one
    std::vector<Clip> done_;   // closed by the length limit, handed out by poll()
};

struct ClipFile { std::string path; uint64_t bytes = 0; double time = 0; };
// The files to delete, oldest first, so that at most maxClips files and maxBytes bytes remain; the newest clip is never in the list.
std::vector<std::string> planEviction(std::vector<ClipFile> files, int maxClips, uint64_t maxBytes);

// Adds one SigMF annotation per match (core:label "trigger", core:comment "rule: text", onair:rule) to a .sigmf-meta text; sample positions come from
// the match time relative to the clip start. Text without an "annotations" array gets one. Returns the text unchanged when it is not a JSON object.
std::string sigmfAddTriggerAnnotations(const std::string& meta, const Clip& clip, double rateHz, uint64_t totalSamples);

std::string jsonEscape(const std::string& s);

}  // namespace dect2::trigger
