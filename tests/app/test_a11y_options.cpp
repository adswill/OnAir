// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Settings > Accessibility (#667): keyboard control choice, focus ring, speech speed and volume mapping, the shortcut list, the settings table
// rows (defaults and a round trip of their values) and the High contrast text colours (7:1 on the panes).
#include "ui/a11y_options.h"
#include "ui/a11y_speech.h"
#include "ui/settings_table.h"
#include <cstdio>
#include <cstring>
#include <string>
using namespace a11y;
static int failures = 0;
#define CHECK(c, ...) do { if (!(c)) { failures++; std::printf("FAIL: " __VA_ARGS__); std::printf("\n"); } } while (0)

int main() {
    CHECK(keyboardNav(0, true) && !keyboardNav(0, false), "automatic follows the speech switch");
    CHECK(keyboardNav(1, false) && !keyboardNav(2, true), "always on / off decide");
    CHECK(focusRingThickness(0, 2.f) == 2.f && focusRingThickness(1, 1.f) == 4.f && focusRingThickness(1, 2.f) == 8.f, "ring thickness");
    CHECK(sapiRate(1.f) == 0 && sapiRate(0.5f) == -10 && sapiRate(2.f) == 10 && sapiRate(9.f) == 10 && sapiRate(0.f) == -10, "SAPI rate");
    CHECK(spdRate(1.f) == 0 && spdRate(0.5f) == -50 && spdRate(2.f) == 100, "speech-dispatcher rate");
    CHECK(spdVolume(100) == 100 && spdVolume(0) == -100 && spdVolume(50) == 0 && spdVolume(500) == 100 && spdVolume(-5) == -100, "speech-dispatcher volume");
    CHECK(avRate(1.f) == 0.5f && avRate(2.f) == 1.f && avRate(0.5f) >= 0.1f, "AVSpeech rate");
    CHECK(speakFocus(true, true) && !speakFocus(true, false) && !speakFocus(false, true), "speak on focus needs both");
    // focus speech text (the existing announcement builder) with the setting words
    CHECK(announcement("Gain##g", "30 dB", Kind::Slider) == "Gain, slider, 30 dB", "focus text");
    int n = 0;
    const Shortcut* sc = shortcuts(n);
    CHECK(n >= 8, "the shortcut list has the read-out keys and the main keys");
    bool f = false, m = false, r = false;
    for (int i = 0; i < n; i++) { CHECK(sc[i].keys[0] && sc[i].what[0], "shortcut %d has keys and text", i); f |= !strcmp(sc[i].keys, "Ctrl+Alt+F"); m |= !strcmp(sc[i].keys, "Ctrl+Alt+M"); r |= !strcmp(sc[i].keys, "Ctrl+Alt+R"); }
    CHECK(f && m && r, "the read-out keys are listed");
    // the settings rows
    int found = 0;
    for (const settings::Info& i : settings::table()) {
        if (strncmp(i.key, "a11y", 4) == 0) { found++; CHECK(!strcmp(i.cat, "Accessibility"), "%s is on the Accessibility page", i.key); }
        if (!strcmp(i.key, "screenReader") || !strcmp(i.key, "reduceMotion") || !strcmp(i.key, "themeMode") || !strcmp(i.key, "uiTextScale")) { found += 100; CHECK(!strcmp(i.cat, "Accessibility"), "%s moved to Accessibility", i.key); }
    }
    CHECK(found == 408, "all rows present (%d)", found);
    // High contrast: text on the panes, at least 7:1
    const contrast::Rgb panes[] = {kHcBlack, kHcGrey, kHcRowBg, kHcHover};
    const contrast::Rgb texts[] = {kHcWhite, kHcYellow, kHcDimText};
    for (const contrast::Rgb& p : panes) for (const contrast::Rgb& t : texts) {
        const float r2 = contrast::ratio(t, p);
        if (&p == &panes[3] && &t == &texts[2]) continue;   // dim text is never drawn on the hover grey
        CHECK(r2 >= contrast::kHcMinRatio, "high contrast text %.2f:1 below 7:1", r2);
    }
    CHECK(contrast::ratio(kHcYellow, kHcBlack) >= 7.f, "the focus ring (yellow) on black");
    if (failures == 0) std::printf("PASS a11y_options\n");
    return failures == 0 ? 0 : 1;
}
