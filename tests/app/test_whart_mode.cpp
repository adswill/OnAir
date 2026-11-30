// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// WirelessHART wiring: the tuning is registered under its engine standard, the mode row, the panel hook, the engine cases and the numbers table.
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include "dect2/engine/mode_tuning.h"
#include "dect2/whart/whart_rx.h"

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
    const dect2::ModeTuning mt = dect2::whartTuning();
    CHECK(mt.stdMode == 909 && dect2::modeTuningById("whart") && dect2::modeTuningById("whart")->stdMode == 909 && dect2::modeTuning(909), "tuning table");
    CHECK(has(readFile("app/ui/mode_table.cpp"), "{907, \"WirelessHART\", 19,"), "mode row");
    CHECK(has(readFile("app/panels/modeui.cpp"), "case 907: return &kWhartUi;"), "panel hook");
    { const std::string a = readFile("app/app.h"); const size_t q = a.find("constexpr int kNumFamilies = "); CHECK(q != std::string::npos && atoi(a.c_str() + q + 29) >= 908, "kNumFamilies"); }
    { const std::string e = readFile("core/include/dect2/engine/engine.h"); const size_t q = e.find("kPollSeqSlots = "); CHECK(q != std::string::npos && atoi(e.c_str() + q + 16) >= 908, "kPollSeqSlots"); }
    CHECK(has(readFile("core/src/engine/engine_telemetry.cpp"), "case 908: return pollStd(rxWhart_, 908, t, seqs[907]"), "telemetry case");
    const std::string modes = readFile("core/src/engine/modes.cpp");
    CHECK(has(modes, "whartTuning()") && has(modes, "case 909: return makeWhartSynth") && has(modes, "case 908: return whartSummary"), "modes.cpp wiring");
    const std::string eng = readFile("core/src/engine/engine.cpp");
    CHECK(has(eng, "if (a == 908) { rxWhart_.feed(x, n); return; }") && has(eng, "case 908: rxWhart_.reset(); break;"), "engine feed and reset");
    CHECK(has(readFile("docs/MODE-NUMBERS.md"), "| WirelessHART | 907 | 909 | 908 | 907 |"), "numbers table");
    CHECK(has(readFile("MODES.md"), "WirelessHART"), "MODES.md entry");
    std::printf(fails ? "whart mode: %d FAILED\n" : "whart mode: all passed\n", fails);
    return fails ? 1 : 0;
}
