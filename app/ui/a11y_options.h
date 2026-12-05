// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Settings > Accessibility (#667): the pure rules behind the options (keyboard control, focus ring, speech speed and volume, the shortcut list,
// the High contrast text colours). No ImGui, so tests/app/test_a11y_options.cpp runs the functions the interface uses.
#pragma once
#include "ui/contrast.h"
#include <algorithm>
#include <cmath>

#ifndef N_
#define N_(s) s   // marks a text for the translation catalogs (app/i18n); tr() runs when it is shown
#endif

namespace a11y {

// "Keyboard control" choice: 0 automatic (on with Speak the interface or a screen reader), 1 always on, 2 off.
inline bool keyboardNav(int choice, bool speechOn) { return choice == 1 ? true : choice == 2 ? false : speechOn; }

// "Focus ring" choice: 0 standard, 1 thick and bright. ImGui draws the ring 2 px thick; the thick ring is 4 px (scaled with the interface).
inline float focusRingThickness(int choice, float uiScale) { return choice == 1 ? std::max(4.f, 4.f * uiScale) : 2.f; }

// Speech speed (1 = the voice's normal speed; 0.5 to 2) and volume (0 to 100) for the three speech back ends.
inline float clampSpeed(float s) { return std::min(2.f, std::max(0.5f, s)); }
inline int clampVolume(float v) { return (int)std::lround(std::min(100.f, std::max(0.f, v))); }
inline int sapiRate(float s) { s = clampSpeed(s); return (int)std::lround(s <= 1.f ? (s - 1.f) * 20.f : (s - 1.f) * 10.f); }   // Windows SAPI: -10 .. 10
inline int spdRate(float s) { return (int)std::lround(std::min(100.f, std::max(-100.f, (clampSpeed(s) - 1.f) * 100.f))); }          // speech-dispatcher: -100 .. 100
inline int spdVolume(float v) { return clampVolume(v) * 2 - 100; }                                                                  // speech-dispatcher: -100 .. 100
inline float avRate(float s) { return std::min(1.f, std::max(0.1f, 0.5f * clampSpeed(s))); }                                        // AVSpeechUtterance: 0.5 is the default

// What the interface says when the focus moves while "Speak when the focus moves" is on; the setting off says nothing.
inline bool speakFocus(bool speechOn, bool speakFocusSetting) { return speechOn && speakFocusSetting; }

struct Shortcut { const char* keys; const char* what; };
// The read-out keys and the main keyboard controls, in the order the Accessibility page lists them (the words are translated where they are shown).
inline const Shortcut* shortcuts(int& n) {
    static const Shortcut t[] = {
        {"Ctrl+Alt+F", N_("Say the frequency")},
        {"Ctrl+Alt+M", N_("Say the mode")},
        {"Ctrl+Alt+R", N_("Say the last decoded message")},
        {"Tab / Shift+Tab", N_("Next / previous control")},
        {"Arrow keys", N_("Move between controls, change a slider or a list")},
        {"Space / Enter", N_("Press a button or switch a checkbox")},
        {"Esc", N_("Close a pop-up or a window")},
        {"Ctrl+,", N_("Open Settings")},
        {"Ctrl+Plus / Ctrl+Minus", N_("Bigger / smaller text")},
        {"Ctrl+Tab", N_("Next window")},
    };
    n = (int)(sizeof t / sizeof t[0]);
    return t;
}

// High contrast theme text and panes (ui2_theme.cpp applies exactly these): the least text-on-pane ratio must stay at 7:1 (contrast::kHcMinRatio).
inline constexpr contrast::Rgb kHcBlack{0.f, 0.f, 0.f}, kHcWhite{1.f, 1.f, 1.f}, kHcYellow{1.f, 0.90f, 0.f}, kHcGrey{0.07f, 0.07f, 0.07f},
    kHcHover{0.22f, 0.22f, 0.22f}, kHcDimText{0.78f, 0.78f, 0.78f}, kHcRowBg{0.14f, 0.14f, 0.14f};

}  // namespace a11y
