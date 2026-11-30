// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// MOBITEX wiring: the tuning is registered under its engine standard, the mode row, the panel hook, the engine cases and the numbers table.
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include "dect2/engine/mode_tuning.h"
#include "dect2/mobitex/mobitex_rcv.h"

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
    const dect2::ModeTuning mt = dect2::mobitexTuning();
    CHECK(mt.stdMode == 912 && dect2::modeTuningById("mobitex") && dect2::modeTuningById("mobitex")->stdMode == 912 && dect2::modeTuning(912), "tuning table");
    CHECK(has(readFile("app/ui/mode_table.cpp"), "{910, \"MOBITEX\", 17,"), "mode row");
    CHECK(has(readFile("app/panels/modeui.cpp"), "case 910: return &kMobitexUi;"), "panel hook");
    { const std::string a = readFile("app/app.h"); const size_t q = a.find("constexpr int kNumFamilies = "); CHECK(q != std::string::npos && atoi(a.c_str() + q + 29) >= 911, "kNumFamilies"); }
    { const std::string e = readFile("core/include/dect2/engine/engine.h"); const size_t q = e.find("kPollSeqSlots = "); CHECK(q != std::string::npos && atoi(e.c_str() + q + 16) >= 911, "kPollSeqSlots"); }
    CHECK(has(readFile("core/src/engine/engine_telemetry.cpp"), "case 911: return pollStd(rxMobitex_, 911, t, seqs[910]"), "telemetry case");
    const std::string modes = readFile("core/src/engine/modes.cpp");
    CHECK(has(modes, "mobitexTuning()") && has(modes, "case 912: return makeMobitexSynth") && has(modes, "case 911: return mobitexSummary"), "modes.cpp wiring");
    const std::string eng = readFile("core/src/engine/engine.cpp");
    CHECK(has(eng, "if (a == 911) { rxMobitex_.feed(x, n); return; }") && has(eng, "case 911: rxMobitex_.reset(); break;"), "engine feed and reset");
    CHECK(has(readFile("docs/MODE-NUMBERS.md"), "| MOBITEX | 910 | 912 | 911 | 910 |"), "numbers table");
    CHECK(has(readFile("MODES.md"), "- **MOBITEX** -"), "MODES.md entry");
    CHECK(has(readFile("tools/ui_layout_check.sh"), "mobitex\t--mode mobitex"), "ui layout check");
    CHECK(has(readFile("server/web/web_policy.cpp"), "\"mobitex\","), "web policy");
    std::printf(fails ? "mobitex mode: %d FAILED\n" : "mobitex mode: all passed\n", fails);
    return fails ? 1 : 0;
}
