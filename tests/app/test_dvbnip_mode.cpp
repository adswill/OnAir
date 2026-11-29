// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// DVB-NIP wiring: the tuning under its engine standard, the mode row, the panel hook, the engine cases, the numbers table and the web policy.
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include "dect2/engine/mode_tuning.h"
#include "dect2/dvbnip/dvbnip_rx.h"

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
    const dect2::ModeTuning mt = dect2::dvbnipTuning();
    CHECK(mt.stdMode == 906 && dect2::modeTuningById("dvbnip") && dect2::modeTuningById("dvbnip")->stdMode == 906 && dect2::modeTuning(906), "tuning table");
    CHECK(has(readFile("app/ui/mode_table.cpp"), "{904, \"DVB-NIP\", 0,"), "mode row");
    CHECK(has(readFile("app/panels/modeui.cpp"), "case 904: return &kDvbNipUi;"), "panel hook");
    { const std::string a = readFile("app/app.h"); const size_t q = a.find("constexpr int kNumFamilies = "); CHECK(q != std::string::npos && atoi(a.c_str() + q + 29) >= 905, "kNumFamilies"); }
    { const std::string e = readFile("core/include/dect2/engine/engine.h"); const size_t q = e.find("kPollSeqSlots = "); CHECK(q != std::string::npos && atoi(e.c_str() + q + 16) >= 905, "kPollSeqSlots"); }
    CHECK(has(readFile("core/src/engine/engine_telemetry.cpp"), "case 905: return pollStd(rxDvbNip_, 905, t, seqs[904]"), "telemetry case");
    const std::string modes = readFile("core/src/engine/modes.cpp");
    CHECK(has(modes, "dvbnipTuning()") && has(modes, "case 906: return makeDvbNipSynth") && has(modes, "case 905: return dvbnipSummary"), "modes.cpp wiring");
    const std::string eng = readFile("core/src/engine/engine.cpp");
    CHECK(has(eng, "if (a == 905) { rxDvbNip_.feed(x, n); return; }") && has(eng, "case 905: rxDvbNip_.reset(); break;"), "engine feed and reset");
    CHECK(has(readFile("server/web/web_policy.cpp"), "\"dvbnip\""), "web policy");
    CHECK(has(readFile("android/tools/mode_order.txt"), "904|"), "android order");
    CHECK(has(readFile("docs/MODE-NUMBERS.md"), "| DVB-NIP | 904 | 906 | 905 | 904 |"), "numbers table");
    CHECK(has(readFile("MODES.md"), "DVB-NIP"), "MODES.md entry");
    std::printf(fails ? "dvbnip mode: %d FAILED\n" : "dvbnip mode: all passed\n", fails);
    return fails ? 1 : 0;
}
