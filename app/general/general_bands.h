// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// General receiver: the band buttons' list, the last frequency kept per band, and the key-to-action map for the tuning keys. Plain logic (no
// ImGui, no App): the screen maps its keys to the codes below and tests this in tests/app/test_general_bands.cpp.
#pragma once

#include <cstddef>
#include <map>
#include <string>

namespace genbands {

// one band button: its name, its range and the service the demodulator follows (the words genlayout::autoPick reads: "fm", "am", "air",
// "pmr", "marine", "ham"; "cb" has no rule, so the demodulator stays as it is)
struct BandSpec { const char* name; double loHz; double hiHz; const char* service; };

// the buttons, in the order of the row: LW, MW, the shortwave broadcast bands (120 m to 10 m), FM, airband, marine, CB, PMR, 2 m, 70 cm
inline const BandSpec* bandList(size_t& n) {
    static const BandSpec kBands[] = {
        {"LW", 148.5e3, 283.5e3, "am"}, {"MW", 526.5e3, 1710e3, "am"},
        {"120 m", 2.3e6, 2.495e6, "am"}, {"90 m", 3.2e6, 3.4e6, "am"}, {"75 m", 3.9e6, 4.0e6, "am"}, {"60 m", 4.75e6, 5.06e6, "am"},
        {"49 m", 5.9e6, 6.2e6, "am"}, {"41 m", 7.2e6, 7.45e6, "am"}, {"31 m", 9.4e6, 9.9e6, "am"}, {"25 m", 11.6e6, 12.1e6, "am"},
        {"22 m", 13.57e6, 13.87e6, "am"}, {"19 m", 15.1e6, 15.8e6, "am"}, {"16 m", 17.48e6, 17.9e6, "am"}, {"15 m", 18.9e6, 19.02e6, "am"},
        {"13 m", 21.45e6, 21.85e6, "am"}, {"11 m", 25.6e6, 26.1e6, "am"}, {"10 m", 28.0e6, 29.7e6, "am"},
        {"FM", 87.5e6, 108.0e6, "fm"}, {"Air", 118e6, 137e6, "air"}, {"Marine", 156e6, 162.05e6, "marine"},
        {"CB", 26.965e6, 27.405e6, "am"}, {"PMR", 446.0e6, 446.2e6, "pmr"}, {"2 m", 144e6, 148e6, "ham"}, {"70 cm", 430e6, 440e6, "ham"}};
    n = sizeof kBands / sizeof kBands[0];
    return kBands;
}

// the band a button names, or nullptr
inline const BandSpec* findBand(const std::string& name) {
    size_t n = 0;
    const BandSpec* b = bandList(n);
    for (size_t i = 0; i < n; i++) if (name == b[i].name) return &b[i];
    return nullptr;
}

// the last frequency heard in each band (the press tunes there again). The screen calls note() with the listening frequency while it is
// inside a band; get() gives the remembered one, or the fallback (the band's start) when none is kept yet.
class BandMemory {
public:
    void note(const std::string& band, double hz) { last_[band] = hz; }
    double get(const std::string& band, double fallbackHz) const {
        const auto it = last_.find(band);
        return it == last_.end() ? fallbackHz : it->second;
    }
    bool has(const std::string& band) const { return last_.count(band) != 0; }
private:
    std::map<std::string, double> last_;
};

// the tuning keys of the General screen. Codes: letters are their upper-case ASCII, '[' and ']' their own; PageUp and PageDown are kPageUp and
// kPageDown (the screen maps its key numbers to these).
enum class KeyAct { None, BandPrev, BandNext, MemPrev, MemNext, Scan, Lockout, Bookmark, Record };
constexpr int kPageUp = 1001;
constexpr int kPageDown = 1002;

inline KeyAct keyAction(int code) {
    switch (code) {
        case kPageUp: return KeyAct::BandPrev;
        case kPageDown: return KeyAct::BandNext;
        case '[': return KeyAct::MemPrev;
        case ']': return KeyAct::MemNext;
        case '/': return KeyAct::Scan;
        case 'L': return KeyAct::Lockout;
        case 'B': return KeyAct::Bookmark;
        case 'R': return KeyAct::Record;
        default: return KeyAct::None;   // Left and Right step through the existing tuning actions; 1-9, Space, M, F, I, C keep their meaning
    }
}

}  // namespace genbands
