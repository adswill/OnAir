// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Thuraya (GMR-1) wiring: the tuning is registered under its engine standard, the mode row, the panel hook, the engine cases and the numbers table.
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include "dect2/engine/mode_tuning.h"
#include "dect2/thuraya/thuraya_rx.h"

static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { std::printf("FAIL line %d: ", __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); fails++; } } while (0)

static std::string readFile(const std::string& rel) {
    std::ifstream in(std::string(DECT2_SOURCE_DIR) + "/" + rel);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}
static bool has(const std::string& s, const char* t) { return s.find(t) != std::string::npos; }

int main() {
    const dect2::ModeTuning mt = dect2::thurayaTuning();
    CHECK(mt.stdMode == 913 && dect2::modeTuningById("thuraya") && dect2::modeTuningById("thuraya")->stdMode == 913 && dect2::modeTuning(913), "tuning table");
    CHECK(mt.minSampleRate <= 250000 && mt.minMhz <= 1525.0 && mt.maxMhz >= 1559.0, "band and sample rate");
    CHECK(has(readFile("app/ui/mode_table.cpp"), "{911, \"Thuraya\", 8,"), "mode row");
    CHECK(has(readFile("app/panels/modeui.cpp"), "case 911: return &kThurayaUi;"), "panel hook");
    { const std::string a = readFile("app/app.h"); const size_t q = a.find("constexpr int kNumFamilies = "); CHECK(q != std::string::npos && atoi(a.c_str() + q + 29) >= 912, "kNumFamilies"); }
    { const std::string e = readFile("core/include/dect2/engine/engine.h"); const size_t q = e.find("kPollSeqSlots = "); CHECK(q != std::string::npos && atoi(e.c_str() + q + 16) >= 912, "kPollSeqSlots"); }
    CHECK(has(readFile("core/src/engine/engine_telemetry.cpp"), "case 912: return pollStd(rxThuraya_, 912, t, seqs[911]"), "telemetry case");
    const std::string modes = readFile("core/src/engine/modes.cpp");
    CHECK(has(modes, "thurayaTuning()") && has(modes, "case 913: return makeThurayaSynth") && has(modes, "case 912: return thurayaSummary"), "modes.cpp wiring");
    const std::string eng = readFile("core/src/engine/engine.cpp");
    CHECK(has(eng, "if (a == 912) { rxThuraya_.feed(x, n); return; }") && has(eng, "case 912: rxThuraya_.reset(); break;"), "engine feed and reset");
    CHECK(has(readFile("core/src/results/engine_results.cpp"), "DECT2_RESULT_SLOT(\"thuraya\", 912, rxThuraya_)"), "results slot");
    CHECK(has(readFile("docs/MODE-NUMBERS.md"), "| Thuraya | 911 | 913 | 912 | 911 |"), "numbers table");
    CHECK(has(readFile("MODES.md"), "Thuraya"), "MODES.md entry");
    std::printf(fails ? "thuraya mode: %d FAILED\n" : "thuraya mode: all passed\n", fails);
    return fails ? 1 : 0;
}
