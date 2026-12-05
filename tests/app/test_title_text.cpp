// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Title / subtitle choice of the mode list (issue #744): the stored setting, its default and the ellipsis cut (app/ui/title_text_logic.h).
#include "ui/settings_table.h"
#include "ui/title_text_logic.h"
#include <cstdio>
#include <cstring>

static int failures = 0;
#define CHECK(c, ...) do { if (!(c)) { failures++; std::printf("FAIL: " __VA_ARGS__); std::printf("\n"); } } while (0)

// every character, ASCII or not, is 10 wide: a fixed font for the test
static float width(const std::string& s) { float n = 0; for (unsigned char c : s) if ((c & 0xC0) != 0x80) n += 10; return n; }

int main() {
    using namespace titletext;
    // the setting: stored key, default Both, in Settings
    const settings::Info* info = nullptr;
    for (const auto& i : settings::table()) if (!std::strcmp(i.key, kPrefKey)) info = &i;
    CHECK(info != nullptr, "the Settings table has %s", kPrefKey);
    if (info) CHECK(info->def == Both, "default keeps today's look (title and subtitle)");
    CHECK(clampParts(-1) == Both && clampParts(7) == Both && clampParts(1) == TitleOnly && clampParts(2) == SubOnly, "stored values are clamped");
    CHECK(nextParts(Both) == TitleOnly && nextParts(TitleOnly) == SubOnly && nextParts(SubOnly) == Both && nextParts(99) == TitleOnly, "cycling visits all three");

    // the cut
    CHECK(ellipsize("abc", 30, width) == "abc", "text that fits is kept");
    CHECK(ellipsize("abcdefgh", 50, width) == "abcd\xE2\x80\xA6", "cut to the width with an ellipsis, got %s", ellipsize("abcdefgh", 50, width).c_str());
    CHECK(width(ellipsize("abcdefgh", 50, width)) <= 50, "never wider than the room");
    CHECK(ellipsize("abcdefgh", 5, width).empty(), "no room even for the ellipsis: nothing");
    CHECK(ellipsize("", 5, width).empty(), "empty stays empty");
    const std::string zh = "\xE7\x9B\xB8\xE4\xBD\x8D\xE5\x99\xAA\xE5\xA3\xB0\xE6\xB5\x8B\xE9\x87\x8F";   // 6 CJK characters
    const std::string cz = ellipsize(zh, 45, width);
    CHECK(cz == "\xE7\x9B\xB8\xE4\xBD\x8D\xE5\x99\xAA\xE2\x80\xA6", "UTF-8 is cut on a character boundary");
    std::printf(failures ? "title_text: %d failure(s)\n" : "title_text: all passed\n", failures);
    return failures ? 1 : 0;
}
