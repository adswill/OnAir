// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Screen reader support (#667): the text OnAir speaks through the system speech (Settings > Accessibility > Speak the interface). No ImGui here, so
// tests/app/test_a11y_speech.cpp runs the very functions the interface uses. The speech itself is in a11y_speech.cpp (Windows, Linux) and
// a11y_speech_cocoa.mm (macOS); the focus hook is in third_party/imgui (ImGuiA11yHook).
#pragma once
#include <cstdio>
#include <string>

namespace a11y {

enum class Kind { Item, Button, Checkbox, Slider, Input, Tree, Menu };

// An ImGui label without its hidden id ("Start##go" -> "Start", "##go" -> "") and without leading icon or symbol bytes that a speech engine would read aloud.
inline std::string visibleLabel(const std::string& label) {
    std::string s = label.substr(0, label.find("##"));
    size_t b = 0;
    while (b < s.size() && (static_cast<unsigned char>(s[b]) < 0x20 || s[b] == ' ')) b++;
    s.erase(0, b);
    while (!s.empty() && (s.back() == ' ' || s.back() == ':')) s.pop_back();
    return s;
}

// The announcement for the focused item: "Gain, slider, 30 dB" / "Auto start, checkbox, checked" / "Start, button". An item with no text of its own is "unlabelled button".
// The words are English; tr() is applied by the caller for the words it passes in (kind names are looked up through `words`, which may be null).
struct Words { const char *button = "button", *checkbox = "checkbox", *slider = "slider", *input = "edit", *tree = "group", *menu = "menu",
                *checked = "checked", *unchecked = "not checked", *expanded = "expanded", *collapsed = "collapsed", *unlabelled = "unlabelled"; };

inline std::string announcement(const std::string& label, const std::string& value, Kind kind, bool on = false, const Words& w = Words()) {
    std::string name = visibleLabel(label);
    const char* k = "";
    switch (kind) {
        case Kind::Button: k = w.button; break;
        case Kind::Checkbox: k = w.checkbox; break;
        case Kind::Slider: k = w.slider; break;
        case Kind::Input: k = w.input; break;
        case Kind::Tree: k = w.tree; break;
        case Kind::Menu: k = w.menu; break;
        case Kind::Item: break;
    }
    if (name.empty()) name = std::string(w.unlabelled) + (*k ? std::string(" ") + k : std::string());
    else if (*k) name += std::string(", ") + k;
    if (kind == Kind::Checkbox) name += std::string(", ") + (on ? w.checked : w.unchecked);
    else if (kind == Kind::Tree || kind == Kind::Menu) name += std::string(", ") + (on ? w.expanded : w.collapsed);
    if (!value.empty()) name += ", " + value;
    return name;
}

// Decoded messages and fast status changes must not flood the speech: at most one announcement per `minGap` seconds, the same text never twice in a row within 2 s.
struct RateLimit {
    double lastT = -1e9; std::string lastText;
    bool allow(double now, const std::string& text, double minGap) {
        if (text.empty()) return false;
        if (now - lastT < minGap) return false;
        if (text == lastText && now - lastT < 2.0) return false;
        lastT = now; lastText = text;
        return true;
    }
};

// The name hidden after "##" ("##Play" -> "Play"), for an item with no visible text. "Name###id" has no hidden name: "".
inline std::string idName(const std::string& label) {
    const size_t p = label.find("##");
    if (p == std::string::npos || label.compare(p, 3, "###") == 0) return std::string();
    return label.substr(p + 2);
}

// Decoded messages: the newest one waiting is spoken, at most once per `minGap` seconds; a message that arrives while another waits replaces it.
struct MessageQueue {
    std::string pending, last; double lastT = -1e9;   // last: the newest message offered, kept for the "read the last decode" key
    void offer(const std::string& text) { if (!text.empty()) { pending = text; last = text; } }
    bool due(double now, std::string& out, double minGap = 3.0) {
        if (pending.empty() || now - lastT < minGap) return false;
        out = pending; pending.clear(); lastT = now;
        return true;
    }
};
inline MessageQueue& messageQueue() { static MessageQueue q; return q; }

// The frequency as it is spoken: "522.0000 MHz" (below 1 MHz: "kHz").
inline std::string spokenFrequency(double mhz) {
    char b[64];
    if (mhz > 0 && mhz < 1.0) std::snprintf(b, sizeof b, "%.3f kHz", mhz * 1000.0); else std::snprintf(b, sizeof b, "%.4f MHz", mhz);
    return b;
}

// A screen reader is running (macOS: VoiceOver; Windows: the screen reader flag; Linux: always false). Platform code in a11y_speech.cpp / a11y_speech_cocoa.mm.
bool systemScreenReaderRunning();

// Speech speed (0.5 to 2, 1 normal) and volume (0 to 100), from Settings > Accessibility; read by speak() in the platform files.
struct SpeechParams { float speed = 1.f, volume = 100.f; };
inline SpeechParams& speechParams() { static SpeechParams p; return p; }
inline void setSpeech(float speed, float volume) { speechParams().speed = speed; speechParams().volume = volume; }

// Platform speech (a11y_speech.cpp / a11y_speech_cocoa.mm). interrupt: cut off what is being said. Returns false when no speech is available.
bool speak(const std::string& text, bool interrupt = true);

}  // namespace a11y
