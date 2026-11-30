// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The Scan view's Report button: it is in the control bar and calls the same debug report as Ctrl+D (debugReportRequest).
// The button is drawn by ImGui, so this checks the wiring in the screen source.
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

static int fails = 0;
#define CHECK(c, fmt, ...) do { if (!(c)) { std::printf("FAIL line %d: " fmt "\n", __LINE__ __VA_OPT__(,) __VA_ARGS__); fails++; } } while (0)   // Flawfinder: ignore (the format is a literal)

static std::string readFile(const std::string& rel) {
    std::ifstream in(std::string(DECT2_SOURCE_DIR) + "/" + rel);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

int main() {
    const std::string ui = readFile("app/scan/scan_view_ui.cpp");
    CHECK(!ui.empty(), "app/scan/scan_view_ui.cpp not read");
    CHECK(ui.find("#include \"../panels/debug_report.h\"") != std::string::npos, "debug_report.h not included");
    CHECK(ui.find("if (ImGui::Button(tr(\"Report\"))) debugReportRequest();") != std::string::npos, "Report button does not call debugReportRequest()");
    CHECK(ui.find("tr(\"Make a problem report") != std::string::npos, "Report button has no help tooltip");
    std::printf(fails ? "ScanReportButton: %d failure(s)\n" : "ScanReportButton: ok\n", fails);
    return fails ? 1 : 0;
}
