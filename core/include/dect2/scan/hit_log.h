// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The scan hit log: one record per held hit (when it was proven, where, what mode, why it counts, how long it was held, which radio, the
// level, tags and the audio file). Pure logic: no UI, no radio, no audio. The file is JSON lines, one hit per line, appended as hits end;
// when the file would pass its size limit it is rotated (hits.jsonl -> hits.1.jsonl -> ... up to `keep` old files). CSV is for export.
#pragma once
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace dect2::scan {

struct HitRecord {
    int64_t atMs = 0;               // unix milliseconds when the hit was proven
    double freqHz = 0;
    std::string mode;
    std::string proof;              // one line: what was decoded or measured
    int64_t durationMs = 0;         // how long the hit was held
    int radio = -1;                 // radio id (-1: unknown)
    double levelDb = 0;             // signal level above the floor, dB
    std::vector<std::string> tags;
    std::string recording;          // file name of the audio WAV (empty: not recorded)
};

// The audio file name of a hit: hit_20261130-101500_93.900MHz_fm.wav (UTC time, frequency in MHz, mode in lower-case ASCII; other characters
// of the mode become '-'). Two hits with the same second, frequency and mode get the same name; the caller adds a suffix if it needs one.
std::string hitFileName(int64_t atMs, double freqHz, const std::string& mode);

// UTC "2026-11-30T10:15:00.123Z" for a unix time in milliseconds.
std::string hitTimeUtc(int64_t atMs);

// One JSON object on one line (no trailing newline): {"time_ms":..,"freq_hz":..,"mode":"..","proof":"..","duration_ms":..,"radio":..,
// "level_db":..,"tags":[..],"recording":".."}. Strings are escaped.
std::string hitToJsonLine(const HitRecord& h);
// Parses a line written by hitToJsonLine. False when the line is not one of those objects.
bool hitFromJsonLine(const std::string& line, HitRecord& out);

// CSV for export: time_utc,time_ms,freq_hz,mode,proof,duration_ms,radio,level_db,tags,recording. Tags are joined with ';'. Fields with a
// comma, a quote or a line break are quoted; line breaks in the proof are turned into spaces so a row is one line.
std::string hitCsvHeader();
std::string hitToCsvRow(const HitRecord& h);
std::string hitsToCsv(const std::vector<HitRecord>& hits);   // header and one row per hit, each line ends with '\n'
// Parses text written by hitsToCsv (the header line is skipped if present). Rows that do not parse are left out.
std::vector<HitRecord> hitsFromCsv(const std::string& text);

// In-memory index for the Log tab: the hits in the order they were added, with lookups by mode and by frequency.
class HitIndex {
public:
    void add(const HitRecord& h);
    void clear();
    size_t size() const { return rows_.size(); }
    const std::vector<HitRecord>& all() const { return rows_; }
    std::vector<HitRecord> byMode(const std::string& mode) const;
    // hits within tolHz of freqHz (tolHz 0: the same frequency only)
    std::vector<HitRecord> nearFreq(double freqHz, double tolHz) const;

private:
    std::vector<HitRecord> rows_;
    std::multimap<std::string, size_t> byMode_;
    std::multimap<double, size_t> byFreq_;
};

// A hit that is being held: opened when the radio parks on it, finished when the hold ends (resume or stop). The duration is the time
// between the two. Pure logic: tests/scan/test_scan_hitlog.cpp.
class OpenHit {
public:
    bool open() const { return open_; }
    void start(const HitRecord& h) { rec_ = h; rec_.durationMs = 0; open_ = true; }
    // Ends the held hit at atMs and gives it back with its duration (never negative). False when no hit is open.
    bool finish(int64_t atMs, HitRecord& out);

private:
    HitRecord rec_;
    bool open_ = false;
};

// The rotated name of a log file: "hits.jsonl" with n = 2 -> "hits.2.jsonl".
std::string hitLogRotatedName(const std::string& path, int n);

// Appends hits to a JSON lines file, rotating it first when the next line would take it past maxBytes. keep: how many rotated files to
// keep (the oldest is dropped). maxBytes 0 turns rotation off.
struct HitLogFile {
    std::string path;
    uint64_t maxBytes = 5u * 1024u * 1024u;
    int keep = 3;

    bool append(const HitRecord& h, std::string& err) const;
    // Reads the rotated files (oldest first) and then the current one. Unreadable lines are skipped.
    std::vector<HitRecord> readAll() const;
};

}  // namespace dect2::scan
