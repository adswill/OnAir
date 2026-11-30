// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Scan hit log (core/include/dect2/scan/hit_log.h): one audio file name per hit, UTC time text, row fields, JSON lines and CSV round trips,
// the in-memory index, and size rotation of the log file.
#include "dect2/scan/hit_log.h"
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

using namespace dect2::scan;

static int gFail = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); gFail++; } } while (0)

static const int64_t kT0 = 1796033700000LL;   // 2026-11-30 10:15:00 UTC

static HitRecord sample(int64_t atMs) {
    HitRecord h;
    h.atMs = atMs;
    h.freqHz = 93900000.0;
    h.mode = "FM";
    h.proof = "carrier 12 dB, RDS";
    h.durationMs = 4200;
    h.radio = 1;
    h.levelDb = 17.5;
    h.tags = {"local", "news"};
    h.recording = "hit_20261130-101500_93.900MHz_fm.wav";
    return h;
}

static void FileNamePerHit() {
    CHECK(hitFileName(kT0, 93900000.0, "FM") == "hit_20261130-101500_93.900MHz_fm.wav");
    CHECK(hitFileName(kT0, 93900000.0, "FM") != hitFileName(kT0, 93950000.0, "FM"));   // same second, other frequency
    CHECK(hitFileName(kT0, 93900000.0, "FM") != hitFileName(kT0, 93900000.0, "DMR"));  // same second and frequency, other mode
    CHECK(hitFileName(kT0 + 1000, 93900000.0, "FM") != hitFileName(kT0, 93900000.0, "FM"));
    CHECK(hitFileName(kT0, 145500000.0, "DMR/TS 2") == "hit_20261130-101500_145.500MHz_dmr-ts-2.wav");
    CHECK(hitFileName(kT0, 145500000.0, "") == "hit_20261130-101500_145.500MHz_unknown.wav");
}

static void UtcText() {
    CHECK(hitTimeUtc(kT0 + 123) == "2026-11-30T10:15:00.123Z");
    CHECK(hitTimeUtc(0) == "1970-01-01T00:00:00.000Z");
    CHECK(hitTimeUtc(-1) == "1969-12-31T23:59:59.999Z");
    CHECK(hitTimeUtc(951782400000LL) == "2000-02-29T00:00:00.000Z");   // leap day
}

static void RowFields() {
    const HitRecord h = sample(kT0);
    const std::string j = hitToJsonLine(h);
    CHECK(j.find("\"time_ms\":1796033700000") != std::string::npos);
    CHECK(j.find("\"freq_hz\":93900000") != std::string::npos);
    CHECK(j.find("\"mode\":\"FM\"") != std::string::npos);
    CHECK(j.find("\"duration_ms\":4200") != std::string::npos);
    CHECK(j.find("\"radio\":1") != std::string::npos);
    CHECK(j.find("\"tags\":[\"local\",\"news\"]") != std::string::npos);
    CHECK(j.find("\"recording\":\"hit_20261130-101500_93.900MHz_fm.wav\"") != std::string::npos);
    CHECK(j.find('\n') == std::string::npos);   // one line per hit
    const std::string row = hitToCsvRow(h);
    CHECK(row.rfind("2026-11-30T10:15:00.000Z,1796033700000,93900000,FM,", 0) == 0);
    CHECK(row.find(",4200,1,17.5,local;news,hit_20261130-101500_93.900MHz_fm.wav") != std::string::npos);
    CHECK(hitCsvHeader() == "time_utc,time_ms,freq_hz,mode,proof,duration_ms,radio,level_db,tags,recording");
}

static void JsonRoundTrip() {
    HitRecord h = sample(kT0 + 777);
    h.proof = "say \"hi\", back\\slash\nnew line\tand tab";
    h.mode = "x";
    h.tags.clear();
    h.recording.clear();
    HitRecord back;
    CHECK(hitFromJsonLine(hitToJsonLine(h), back));
    CHECK(back.atMs == h.atMs);
    CHECK(back.freqHz == h.freqHz);
    CHECK(back.mode == h.mode);
    CHECK(back.proof == h.proof);
    CHECK(back.durationMs == h.durationMs);
    CHECK(back.radio == h.radio);
    CHECK(back.levelDb == h.levelDb);
    CHECK(back.tags.empty());
    CHECK(back.recording.empty());

    HitRecord full = sample(kT0);
    HitRecord got;
    CHECK(hitFromJsonLine(hitToJsonLine(full), got));
    CHECK(got.tags == full.tags);
    CHECK(got.recording == full.recording);
    CHECK(!hitFromJsonLine("not json", got));
    CHECK(!hitFromJsonLine("{", got));
    CHECK(!hitFromJsonLine("{\"time_ms\":}", got));
    CHECK(hitFromJsonLine("{\"time_ms\":5,\"extra\":[1,{\"a\":\"]\"}],\"freq_hz\":2}", got));   // unknown keys are skipped
    CHECK(got.atMs == 5 && got.freqHz == 2.0);
}

static void CsvRoundTrip() {
    std::vector<HitRecord> hits;
    hits.push_back(sample(kT0));
    HitRecord comma = sample(kT0 + 5000);
    comma.proof = "a, \"quoted\" proof";
    comma.tags.clear();
    comma.recording = "";
    hits.push_back(comma);
    const std::string text = hitsToCsv(hits);
    CHECK(text.rfind(hitCsvHeader() + "\n", 0) == 0);
    const std::vector<HitRecord> back = hitsFromCsv(text);
    CHECK(back.size() == 2);
    if (back.size() == 2) {
        CHECK(back[0].atMs == kT0);
        CHECK(back[0].freqHz == 93900000.0);
        CHECK(back[0].tags == hits[0].tags);
        CHECK(back[0].recording == hits[0].recording);
        CHECK(back[1].proof == comma.proof);
        CHECK(back[1].tags.empty());
        CHECK(back[1].durationMs == 4200);
        CHECK(back[1].levelDb == 17.5);
    }
    CHECK(hitsFromCsv("time_utc,time_ms\nbroken row\n").empty());
}

static void Index() {
    HitIndex ix;
    HitRecord a = sample(kT0), b = sample(kT0 + 1000), c = sample(kT0 + 2000);
    b.mode = "DMR";
    b.freqHz = 145500000.0;
    c.freqHz = 93900500.0;
    ix.add(a);
    ix.add(b);
    ix.add(c);
    CHECK(ix.size() == 3);
    CHECK(ix.byMode("FM").size() == 2);
    CHECK(ix.byMode("FM")[0].atMs == kT0);
    CHECK(ix.byMode("FM")[1].atMs == kT0 + 2000);
    CHECK(ix.byMode("DMR").size() == 1);
    CHECK(ix.byMode("AM").empty());
    CHECK(ix.nearFreq(93900000.0, 0).size() == 1);
    CHECK(ix.nearFreq(93900000.0, 1000000.0).size() == 2);   // 93.9 and 93.9005 MHz, not 145.5
    CHECK(ix.nearFreq(93900000.0, 1000000.0)[1].atMs == kT0 + 2000);
    ix.clear();
    CHECK(ix.size() == 0 && ix.byMode("FM").empty());
}

// park, resume: one finished row with its duration; a stray resume adds nothing; a second park is a second row; a clock that went back
// gives 0, never a negative duration
static void ParkResume() {
    OpenHit oh;
    HitRecord out;
    CHECK(!oh.finish(kT0, out));                       // nothing open: nothing finished
    HitRecord h = sample(kT0);
    h.recording = "hit_20261130-101500_93.900MHz_fm.wav";
    oh.start(h);
    CHECK(oh.open());
    CHECK(oh.finish(kT0 + 4200, out));                 // resume after 4.2 s
    CHECK(!oh.open());
    CHECK(out.atMs == kT0);
    CHECK(out.durationMs == 4200);
    CHECK(out.recording == "hit_20261130-101500_93.900MHz_fm.wav");
    CHECK(!oh.finish(kT0 + 9000, out));                // a second resume does nothing
    oh.start(sample(kT0 + 10000));                     // park again
    CHECK(oh.finish(kT0 + 10000, out));                // stop at once: zero length
    CHECK(out.durationMs == 0);
    oh.start(sample(kT0 + 20000));
    CHECK(oh.finish(kT0 + 19000, out));                // clock went back
    CHECK(out.durationMs == 0);
}

static void RotatedNames() {
    CHECK(hitLogRotatedName("/a/hits.jsonl", 2) == "/a/hits.2.jsonl");
    CHECK(hitLogRotatedName("hits", 1) == "hits.1");
    CHECK(hitLogRotatedName("dir.d/hits", 1) == "dir.d/hits.1");
}

static void RotationAndReadBack() {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "onair_scan_hitlog_test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    const std::string path = (dir / "hits.jsonl").string();

    HitRecord probe = sample(kT0);
    probe.tags.clear();
    probe.recording.clear();
    const uint64_t line = hitToJsonLine(probe).size() + 1;   // every hit below has the same length
    HitLogFile rot;
    rot.path = path;
    rot.maxBytes = line * 2 + line / 2;                     // two hits per file
    rot.keep = 2;
    for (int i = 0; i < 10; i++) {
        HitRecord h = probe;
        h.atMs = kT0 + i * 1000;
        std::string err;
        CHECK(rot.append(h, err));
    }
    CHECK(fs::exists(path));
    CHECK(fs::exists(hitLogRotatedName(path, 1)));
    CHECK(fs::exists(hitLogRotatedName(path, 2)));
    CHECK(!fs::exists(hitLogRotatedName(path, 3)));

    // 10 hits written in pairs: the current file and two rotated ones keep the last 6, oldest first
    const std::vector<HitRecord> got = rot.readAll();
    CHECK(got.size() == 6);
    if (got.size() == 6) {
        for (size_t k = 0; k < got.size(); k++) CHECK(got[k].atMs == kT0 + (int64_t)(k + 4) * 1000);
    }

    // a file that was never written reads as empty, and a log with no rotation keeps everything
    HitLogFile none;
    none.path = (dir / "missing.jsonl").string();
    CHECK(none.readAll().empty());
    HitLogFile plain;
    plain.path = (dir / "plain.jsonl").string();
    plain.maxBytes = 0;
    std::string err;
    for (int i = 0; i < 5; i++) { HitRecord h = probe; h.atMs = kT0 + i; CHECK(plain.append(h, err)); }
    CHECK(plain.readAll().size() == 5);
    CHECK(!fs::exists(hitLogRotatedName(plain.path, 1)));

    fs::remove_all(dir, ec);   // only the folder this test made
}

int main() {
    FileNamePerHit();
    UtcText();
    RowFields();
    JsonRoundTrip();
    CsvRoundTrip();
    Index();
    RotatedNames();
    ParkResume();
    RotationAndReadBack();
    if (gFail) { printf("%d failures\n", gFail); return 1; }
    printf("scan_hitlog OK\n");
    return 0;
}
