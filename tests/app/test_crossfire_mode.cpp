// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Crossfire wiring: the tuning is registered under its engine standard, the mode row, the panel hook, the engine cases and the numbers table.
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include "dect2/engine/mode_tuning.h"
#include "dect2/rclink/rc_rx.h"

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
    const dect2::ModeTuning mt = dect2::crossfireTuning();
    CHECK(mt.stdMode == 908 && dect2::modeTuningById("crossfire") && dect2::modeTuningById("crossfire")->stdMode == 908 && dect2::modeTuning(908), "tuning table");
    CHECK(mt.minSampleRate == 6e6 && mt.minMhz == 860 && mt.maxMhz == 930 && mt.defMhz == 915, "tuning range");
    CHECK(has(readFile("app/ui/mode_table.cpp"), "{906, \"TBS Crossfire\", 19,"), "mode row");
    CHECK(has(readFile("app/panels/modeui.cpp"), "case 906: return &kCrossfireUi;"), "panel hook");
    { const std::string a = readFile("app/app.h"); const size_t q = a.find("constexpr int kNumFamilies = "); CHECK(q != std::string::npos && atoi(a.c_str() + q + 29) >= 907, "kNumFamilies"); }
    { const std::string e = readFile("core/include/dect2/engine/engine.h"); const size_t q = e.find("kPollSeqSlots = "); CHECK(q != std::string::npos && atoi(e.c_str() + q + 16) >= 907, "kPollSeqSlots"); }
    CHECK(has(readFile("core/src/engine/engine_telemetry.cpp"), "case 907: return pollStd(rxXf_, 907, t, seqs[906]"), "telemetry case");
    const std::string modes = readFile("core/src/engine/modes.cpp");
    CHECK(has(modes, "crossfireTuning()") && has(modes, "case 907: return rcSummary"), "modes.cpp wiring");
    const std::string eng = readFile("core/src/engine/engine.cpp");
    CHECK(has(eng, "if (a == 907) { rxXf_.feed(x, n); return; }") && has(eng, "case 907: rxXf_.reset(); break;"), "engine feed and reset");
    CHECK(has(readFile("core/src/engine/engine_place.cpp"), "case 907: rxXf_.configure(r); break;") && has(readFile("core/src/engine/engine_place.cpp"), "case 907: rxXf_.setSignalOffset(o);"), "engine configure and place");
    CHECK(has(readFile("core/src/engine/engine_start.cpp"), "rxXf_.setProtocols(rclink::Crossfire);"), "only the Crossfire identifier on");
    CHECK(has(readFile("docs/MODE-NUMBERS.md"), "| TBS Crossfire | 906 | 908 | 907 | 906 |"), "numbers table");
    CHECK(has(readFile("MODES.md"), "TBS Crossfire"), "MODES.md entry");
    std::printf(fails ? "crossfire mode: %d FAILED\n" : "crossfire mode: all passed\n", fails);
    return fails ? 1 : 0;
}
