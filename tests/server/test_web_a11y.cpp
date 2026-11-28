// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The server's web page for screen readers (#667, #585): every <select>, <input> and <button> has an accessible name (a wrapping <label>, aria-label or
// its own text), the status, error and decode areas are live regions, and the canvases have a text alternative.
#include "web_ui.h"
#include <cstdio>
#include <string>
static int failures = 0;
#define CHECK(c, ...) do { if (!(c)) { failures++; std::printf("FAIL: " __VA_ARGS__); std::printf("\n"); } } while (0)

int main() {
    const std::string h = onair_server::kIndexHtml;
    const size_t bodyEnd = h.find("<script>");
    const std::string page = h.substr(0, bodyEnd);
    int controls = 0;
    for (const char* tag : {"<select", "<input", "<button"}) {
        for (size_t p = page.find(tag); p != std::string::npos; p = page.find(tag, p + 1)) {
            controls++;
            const size_t gt = page.find('>', p);
            const std::string open = page.substr(p, gt - p);
            bool named = open.find("aria-label=") != std::string::npos;
            if (!named && std::string(tag) == "<button") {
                const size_t lt = page.find('<', gt + 1);
                named = lt != std::string::npos && lt > gt + 1;   // text inside the button
            } else if (!named) {
                const size_t lab = page.rfind("<label", p);   // a <label> still open before the control
                named = lab != std::string::npos && page.find("</label>", lab) > p;
            }
            CHECK(named, "control without an accessible name: %s", open.c_str());
        }
    }
    CHECK(controls >= 7, "the page has its controls (%d)", controls);
    CHECK(page.find("aria-live=") != std::string::npos, "a live region for status changes");
    CHECK(page.find("role=\"alert\"") != std::string::npos, "errors are announced");
    for (size_t p = page.find("<canvas"); p != std::string::npos; p = page.find("<canvas", p + 1))
        CHECK(page.substr(p, page.find('>', p) - p).find("aria-label=") != std::string::npos, "canvas without a text alternative");
    CHECK(page.find("<html lang=") != std::string::npos, "page language");
    if (failures) { std::printf("%d failure(s)\n", failures); return 1; }
    std::printf("web a11y: %d controls ok\n", controls);
    return 0;
}
