// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Sweep tab layout: one control row (Start, Whole span, range, preset list), and everything else (exclude, priority, checks, preset save/delete,
// trace toggles, recording) under one Advanced header. Source-level check, no UI is run.
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { std::printf("FAIL line %d: ", __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); fails++; } } while (0)

static std::string readFile(const std::string& rel) {
    std::ifstream in(std::string(DECT2_SOURCE_DIR) + "/" + rel);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

// the text from the first occurrence of a to the first occurrence of b after it (empty when either is missing)
static std::string between(const std::string& s, const std::string& a, const std::string& b) {
    const size_t i = s.find(a);
    if (i == std::string::npos) return "";
    const size_t j = s.find(b, i + a.size());
    return j == std::string::npos ? "" : s.substr(i, j - i);
}

int main() {
    const std::string ui = readFile("app/scan/fast_scan_ui.cpp");
    const std::string ctl = between(ui, "void controls(App& a) {", "void body(App& a) {");
    const std::string adv = between(ctl, "const bool adv = ImGui::TreeNode(", "    if (ch) {");
    const std::string bod = ui.substr(ui.find("void body(App& a) {"));

    CHECK(!ctl.empty(), "controls() not found in fast_scan_ui.cpp");
    // the row: Start/Stop, Whole span, the range box and the preset list come before the Advanced header
    const size_t row = ctl.find("presetCombo();");
    CHECK(row != std::string::npos && row < ctl.find("ImGui::TreeNode(trw(\"Advanced\"))"), "preset list is not in the control row");
    CHECK(ctl.find("tr(\"Whole span\")") < ctl.find("tr(\"bands MHz\")") && ctl.find("tr(\"bands MHz\")") < row, "row order: Whole span, range, preset");
    // everything else sits under Advanced
    for (const char* t : {"tr(\"exclude MHz\")", "tr(\"priority MHz\")", "tr(\"automatic step and dwell\")", "tr(\"confirmed channels only\")",
                          "tr(\"name new signals\")", "tr(\"HackRF firmware sweep\")", "tr(\"record hits\")", "presetEdit();", "tr(\"Reset traces\")", "tr(\"current\")"})
        CHECK(!adv.empty() && adv.find(t) != std::string::npos, "%s is not under the Advanced header", t);
    CHECK(ctl.find("tr(\"exclude MHz\")") > ctl.find("TreeNode(trw(\"Advanced\"))"), "exclude box drawn outside Advanced");
    // the trace row left the body (the hint line stays there)
    CHECK(bod.find("tr(\"Reset traces\")") == std::string::npos && bod.find("tr(\"current\")") == std::string::npos, "trace toggles still drawn in body()");
    CHECK(bod.find("tr(\"click: tune") != std::string::npos, "body() hint line is gone");

    std::printf("%s: %d failure(s)\n", fails ? "FAIL" : "PASS", fails);
    return fails ? 1 : 0;
}
