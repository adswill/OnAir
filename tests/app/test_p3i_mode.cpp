// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// PilotAware P3i wiring: the tuning is registered under its engine standard, the mode row, the panel hook, the engine cases and the numbers table.
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include "dect2/engine/mode_tuning.h"
#include "dect2/p3i/p3i_rx.h"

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
    const dect2::ModeTuning mt = dect2::p3iTuning();
    CHECK(mt.stdMode == 911 && dect2::modeTuningById("p3i") && dect2::modeTuningById("p3i")->stdMode == 911 && dect2::modeTuning(911), "tuning table");
    CHECK(has(readFile("app/ui/mode_table.cpp"), "{909, \"PilotAware P3i\", 5,"), "mode row");
    CHECK(has(readFile("app/panels/modeui.cpp"), "case 909: return &kP3iUi;"), "panel hook");
    { const std::string a = readFile("app/app.h"); const size_t q = a.find("constexpr int kNumFamilies = "); CHECK(q != std::string::npos && atoi(a.c_str() + q + 29) >= 910, "kNumFamilies"); }
    { const std::string e = readFile("core/include/dect2/engine/engine.h"); const size_t q = e.find("kPollSeqSlots = "); CHECK(q != std::string::npos && atoi(e.c_str() + q + 16) >= 910, "kPollSeqSlots"); }
    CHECK(has(readFile("core/src/engine/engine_telemetry.cpp"), "case 910: return pollStd(rxP3i_, 910, t, seqs[909]"), "telemetry case");
    const std::string modes = readFile("core/src/engine/modes.cpp");
    CHECK(has(modes, "p3iTuning()") && has(modes, "case 911: return makeP3iSynth") && has(modes, "case 910: return p3iSummary"), "modes.cpp wiring");
    const std::string eng = readFile("core/src/engine/engine.cpp");
    CHECK(has(eng, "if (a == 910) { rxP3i_.feed(x, n); return; }") && has(eng, "case 910: rxP3i_.reset(); break;"), "engine feed and reset");
    CHECK(has(readFile("core/src/results/engine_results.cpp"), "DECT2_RESULT_SLOT(\"p3i\", 910, rxP3i_)"), "results slot");
    CHECK(has(readFile("docs/MODE-NUMBERS.md"), "| PilotAware P3i | 909 | 911 | 910 | 909 |"), "numbers table");
    CHECK(has(readFile("MODES.md"), "PilotAware P3i"), "MODES.md entry");
    std::printf(fails ? "p3i mode: %d FAILED\n" : "p3i mode: all passed\n", fails);
    return fails ? 1 : 0;
}
