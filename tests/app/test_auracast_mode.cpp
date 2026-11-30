// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Auracast wiring: the tuning is registered under its engine standard, the mode row, the panel hook, the engine cases and the numbers table.
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include "dect2/engine/mode_tuning.h"
#include "dect2/auracast/auracast_rx.h"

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
    const dect2::ModeTuning mt = dect2::auracastTuning();
    CHECK(mt.stdMode == 904 && dect2::modeTuningById("auracast") && dect2::modeTuningById("auracast")->stdMode == 904 && dect2::modeTuning(904), "tuning table");
    CHECK(mt.minSampleRate >= 8000000, "minimum sample rate");
    CHECK(has(readFile("app/ui/mode_table.cpp"), "{902, \"Auracast\", 21,"), "mode row");
    CHECK(has(readFile("app/panels/modeui.cpp"), "case 902: return &kAuracastUi;"), "panel hook");
    { const std::string a = readFile("app/app.h"); const size_t q = a.find("constexpr int kNumFamilies = "); CHECK(q != std::string::npos && atoi(a.c_str() + q + 29) >= 903, "kNumFamilies"); }
    { const std::string e = readFile("core/include/dect2/engine/engine.h"); const size_t q = e.find("kPollSeqSlots = "); CHECK(q != std::string::npos && atoi(e.c_str() + q + 16) >= 903, "kPollSeqSlots"); }
    CHECK(has(readFile("core/src/engine/engine_telemetry.cpp"), "case 903: return pollStd(rxAuracast_, 903, t, seqs[902]"), "telemetry case");
    const std::string modes = readFile("core/src/engine/modes.cpp");
    CHECK(has(modes, "auracastTuning()") && has(modes, "case 904: return makeAuracastSynth") && has(modes, "case 903: return auracastSummary"), "modes.cpp wiring");
    const std::string eng = readFile("core/src/engine/engine.cpp");
    CHECK(has(eng, "if (a == 903) { rxAuracast_.feed(x, n); return; }") && has(eng, "case 903: rxAuracast_.reset(); break;"), "engine feed and reset");
    CHECK(has(readFile("docs/MODE-NUMBERS.md"), "| Auracast | 902 | 904 | 903 | 902 |"), "numbers table");
    CHECK(has(readFile("MODES.md"), "Auracast"), "MODES.md entry");
    std::printf(fails ? "auracast mode: %d FAILED\n" : "auracast mode: all passed\n", fails);
    return fails ? 1 : 0;
}
