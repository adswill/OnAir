// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The Mode Browser's pure logic (no ImGui, no mode table): tags, the filter, the grid layout, keyboard moves, the recent list and the
// "does my radio fit this mode" check. app/ui/mode_picker.cpp draws it; tests/app/test_mode_picker.cpp tests it.
#pragma once
#include "mode_groups.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <string>
#include <vector>

namespace modepick {

// ---- tags (the chips of the browser) ----
enum Tag : uint32_t {
    TBroadcast = 1u << 0, TAviation = 1u << 1, TMarine = 1u << 2, TVoice = 1u << 3, TSatellite = 1u << 4, TAmateur = 1u << 5,
    TData = 1u << 6, TTv = 1u << 7, TWeather = 1u << 8, THf = 1u << 9, TSensors = 1u << 10, TPlugins = 1u << 11,
};
constexpr int kNumTags = 12;
inline const char* tagName(int i) {
    static const char* const n[kNumTags] = {"Broadcast", "Aviation", "Marine", "Voice", "Satellite", "Amateur", "Data", "TV", "Weather", "HF", "Sensors", "Plugins"};
    return i >= 0 && i < kNumTags ? n[i] : "";
}
// "needs" bits: shown as a note on the preview card, never blocking
enum Need : uint8_t { NDish = 1, NWideRadio = 2, NPlugin = 4, NCodec = 8, NCable = 16, NActiveAnt = 32 };

// the chips a group is under (the group numbers are modegroups::Id in mode_groups.h, the order of kGroupNames in mode_table.cpp). Every built-in
// group is under at least one chip but the three that hold the general tools and the custom modes, which have their own tabs and the search.
inline uint32_t tagsOfGroup(int g) {
    using namespace modegroups;
    switch (g) {
        case TV: return TTv | TBroadcast;
        case BroadcastRadio: return TBroadcast;
        case AircraftDatalinks: case NavaidsRadar: case Radar: case DronesLightAviation: return TAviation | TData;
        case Maritime: return TMarine | TData;
        case Navigation: case MobileDataSats: case CubeSats: case RescueTracking: return TSatellite;
        case WeatherSatsLow: case WeatherSatsHigh: return TSatellite | TWeather;
        case WeatherSondes: case Science: return TWeather;
        case TwoWayRadio: return TVoice;
        case CellularRail: case Pagers: return TData;
        case SmartDevices: case MeshLora: case RadioControl: case WirelessNetworks: case VehiclesRoads: return TSensors | TData;
        case AmateurWeak: case AmateurText: case AmateurImages: return TAmateur | TData | THf;
        case AmateurVoicePacket: return TAmateur | TVoice;
        case HfData: case HfTelegraph: case HfMonitoring: return THf | TData;
        case Plugins: return TPlugins;
        case KrisCustom: return TData;
        default: return 0;
    }
}
// a few modes whose tags differ from their group's, by name
inline uint32_t tagsOfName(const std::string& n) {
    if (n == "Marine VHF") return TVoice | TMarine;
    if (n == "HFGCS / HF voice") return TVoice | THf | TAviation;
    if (n == "Airband" || n == "Airband voice") return TVoice | TAviation;
    if (n == "VOR / ILS" || n == "NDB") return TAviation;
    if (n == "NAVTEX" || n == "DSC" || n == "Weather fax") return TMarine | THf;
    if (n == "Meteor-M LRPT" || n == "GOES HRIT" || n == "Elektro-L" || n == "GK-2A LRIT" || n == "GK-2A HRIT" || n == "FY-4 LRIT" || n == "FY-4A HRIT-II/III" || n == "FY-2 S-VISSR") return TSatellite | TWeather;
    if (n == "GNSS") return TSatellite;
    if (n == "FM" || n == "DAB") return TBroadcast;
    return 0;
}
inline uint32_t tagsOf(int group, const std::string& name) {
    const uint32_t o = tagsOfName(name);
    return o ? o : tagsOfGroup(group);
}

// ---- items and the filter ----
struct Item {
    std::string name, group, text;   // text: lower-case name + sub + blurb + keys (+ the translated sub), for the search
    std::string head, desc;          // ranked search: head = name + sub + keys, desc = blurb + group; both empty = text only, as a description
    int groupIdx = 0;
    uint32_t tags = 0;
    bool active = false, hidden = false, fav = false, fits = true;
};
inline std::string lower(std::string s) { for (char& c : s) c = (char)std::tolower((unsigned char)c); return s; }
// letters and digits only, lower case: "ADS-B" -> "adsb" (the search text carries this too, so "adsb" finds "ADS-B")
inline std::string squash(const std::string& s) { std::string o; for (char c : s) if (std::isalnum((unsigned char)c)) o += (char)std::tolower((unsigned char)c); return o; }
// ---- the search: strict and ranked ----
// Words are runs of letters and digits ("ADS-B" is "ads" and "b"). A query word of two or more characters must start a word of the text, a
// one-character query word must be a whole word; it is never looked for inside other words. Name, sub line and keywords (the "head") decide
// first; the description only counts when all the query words start words that sit close together there.
inline std::vector<std::string> words(const std::string& s) {
    std::vector<std::string> v;
    std::string cur;
    for (char c : s) {
        if (std::isalnum((unsigned char)c)) cur += (char)std::tolower((unsigned char)c);
        else if (!cur.empty()) { v.push_back(cur); cur.clear(); }
    }
    if (!cur.empty()) v.push_back(cur);
    return v;
}
// 2 = the whole word, 1 = a word that starts with it (two characters or more), 0 = no hit
inline int wordHit(const std::vector<std::string>& t, const std::string& w) {
    int best = 0;
    for (const std::string& x : t) {
        if (x == w) return 2;
        if (w.size() >= 2 && x.size() > w.size() && x.compare(0, w.size(), w) == 0) best = 1;
    }
    return best;
}
// all the query words start words within a window a little wider than the query (the text is a sentence, not a bag of keywords)
inline bool nearMatch(const std::vector<std::string>& t, const std::vector<std::string>& qw) {
    if (qw.empty()) return false;
    const size_t win = qw.size() + 2;
    for (size_t s = 0; s < t.size(); s++) {
        bool ok = true;
        for (const std::string& w : qw) {
            bool hit = false;
            for (size_t i = s; i < t.size() && i < s + win && !hit; i++) hit = t[i] == w || (w.size() >= 2 && t[i].compare(0, w.size(), w) == 0);
            if (!hit) { ok = false; break; }
        }
        if (ok) return true;
    }
    return false;
}
// the rank of one mode for a query: -1 = no match, higher = better. name: the mode name, head: name + sub + extra search words, desc: the blurb.
inline int score(const std::string& name, const std::string& head, const std::string& desc, const std::string& query) {
    const std::vector<std::string> qw = words(query);
    if (qw.empty()) return -1;
    std::vector<std::string> hw = words(head);
    if (!hw.empty()) hw.push_back(squash(name));   // "adsb" finds "ADS-B ..." (the name without its punctuation is a word too)
    int sum = 0;
    bool all = !hw.empty();
    for (const std::string& w : qw) { const int h = wordHit(hw, w); if (!h) { all = false; break; } sum += h; }
    if (all) {
        const std::vector<std::string> nw = words(name);
        const std::string sn = squash(name), sq = squash(query);
        int r = 1000 + sum * 10;
        if (sn == sq) r += 600;
        else if (!sq.empty() && sn.compare(0, sq.size(), sq) == 0) r += 300;
        for (const std::string& w : qw) r += wordHit(nw, w) * 50;
        return r;
    }
    return nearMatch(words(desc), qw) ? 100 : -1;
}
// the matcher of a flat text (tests and the lists): the text counts as a description
inline bool textMatches(const std::string& lowerText, const std::string& query) {
    const std::vector<std::string> qw = words(query);
    return qw.empty() || nearMatch(words(lowerText), qw);
}

enum Tab { TabAll, TabFav, TabRecent, TabFit, kNumTabs };
struct Query {
    std::string text;
    int tab = TabAll;
    uint32_t tags = 0;       // chips: all must be set on the item (AND)
    bool showHidden = false;
    int group = -1;          // the rail: one group, or -1
    const std::vector<std::string>* recent = nullptr;   // for TabRecent, most recent first
};
// rank of an item for the search text: -1 no match, higher is better
inline int itemScore(const Item& it, const std::string& text) {
    if (text.empty()) return 0;
    return it.head.empty() ? score(it.name, std::string(), it.text, text) : score(it.name, it.head, it.desc, text);
}
// Does the item pass everything but the tab? (the tab counts use this too)
inline bool passes(const Item& it, const Query& q, bool ignoreTags = false) {
    const bool searching = !q.text.empty();
    if (it.hidden && !it.active && !searching && !q.showHidden) return false;   // the active mode is never hidden; a search finds hidden ones
    if (q.group >= 0 && it.groupIdx != q.group) return false;
    if (!ignoreTags && (it.tags & q.tags) != q.tags) return false;
    return itemScore(it, q.text) >= 0;
}
inline bool inTab(const Item& it, int tab, const Query& q) {
    switch (tab) {
        case TabFav: return it.fav;
        case TabRecent: return q.recent && std::find(q.recent->begin(), q.recent->end(), it.name) != q.recent->end();
        default: return true;   // All, and Compatible (which greys, never removes)
    }
}
// indices of the items to draw: table order (groups in order), or the recent order for the Recent tab
inline std::vector<int> filter(const std::vector<Item>& items, const Query& q) {
    std::vector<int> out;
    for (int i = 0; i < (int)items.size(); i++) if (passes(items[i], q) && inTab(items[i], q.tab, q)) out.push_back(i);
    if (!q.text.empty()) std::stable_sort(out.begin(), out.end(), [&](int a, int b) { return itemScore(items[a], q.text) > itemScore(items[b], q.text); });
    if (q.tab == TabRecent && q.recent) {
        auto rank = [&](int i) { return (int)(std::find(q.recent->begin(), q.recent->end(), items[i].name) - q.recent->begin()); };
        std::stable_sort(out.begin(), out.end(), [&](int a, int b) { return rank(a) < rank(b); });
    }
    return out;
}
// chip counts for dimming: how many items a chip would leave in the current tab
inline int countWithTag(const std::vector<Item>& items, const Query& q, int tagIdx) {
    Query c = q; c.tags |= (1u << tagIdx);
    int n = 0;
    for (const Item& it : items) if (passes(it, c) && inTab(it, q.tab, q)) n++;
    return n;
}
inline int countFit(const std::vector<Item>& items, const Query& q) {
    int n = 0;
    for (const Item& it : items) if (passes(it, q) && it.fits) n++;
    return n;
}

// ---- recent list: most recent first, no duplicates, capped ----
constexpr size_t kRecentCap = 12;
inline void recentPush(std::vector<std::string>& r, const std::string& name) {
    r.erase(std::remove(r.begin(), r.end(), name), r.end());
    r.insert(r.begin(), name);
    if (r.size() > kRecentCap) r.resize(kRecentCap);
}
inline std::vector<std::string> recentParse(const std::string& s) {   // "a|b|c", order kept
    std::vector<std::string> v;
    size_t b = 0;
    while (b <= s.size()) {
        size_t e = s.find('|', b);
        if (e == std::string::npos) e = s.size();
        if (e > b) v.push_back(s.substr(b, e - b));
        b = e + 1;
    }
    if (v.size() > kRecentCap) v.resize(kRecentCap);
    return v;
}
inline std::string recentJoin(const std::vector<std::string>& v) {
    std::string out;
    for (const std::string& s : v) { if (!out.empty()) out += "|"; out += s; }
    return out;
}

// ---- layout: columns of tiles, and moving a focus cell over sections (family headers) ----
struct Cols { int n = 1; float tileW = 150; };
inline Cols columns(float availW, float gap, float minW, float maxW) {
    Cols c;
    availW = std::max(availW, minW);
    c.n = std::max(1, (int)std::floor((availW + gap) / (minW + gap)));
    c.tileW = (availW - gap * (c.n - 1)) / c.n;
    if (c.tileW > maxW) {   // wide window: more columns of at most maxW if that fits, else stretch no more than maxW
        c.n = std::max(c.n, (int)std::ceil((availW + gap) / (maxW + gap)));
        c.tileW = (availW - gap * (c.n - 1)) / c.n;
    }
    return c;
}
// sizes: the tile count of each section in draw order. Moves the flat index; the result stays inside [0, total).
enum Move { Left, Right, Up, Down, Home, End, PageUp, PageDown };
inline int moveFocus(const std::vector<int>& sizes, int cols, int idx, Move m) {
    int total = 0;
    for (int s : sizes) total += s;
    if (total == 0) return 0;
    idx = std::clamp(idx, 0, total - 1);
    cols = std::max(1, cols);
    // locate: section start, local index
    int sec = 0, start = 0;
    while (sec + 1 < (int)sizes.size() && idx >= start + sizes[sec]) { start += sizes[sec]; sec++; }
    auto secStart = [&](int s) { int t = 0; for (int i = 0; i < s; i++) t += sizes[i]; return t; };
    auto prevNonEmpty = [&](int s) { while (--s >= 0 && sizes[s] == 0) {} return s; };
    auto nextNonEmpty = [&](int s) { while (++s < (int)sizes.size() && sizes[s] == 0) {} return s < (int)sizes.size() ? s : -1; };
    int local = idx - start, col = local % cols, row = local / cols;
    auto up = [&](int steps) {
        for (int k = 0; k < steps; k++) {
            if (row > 0) { row--; continue; }
            int p = prevNonEmpty(sec);
            if (p < 0) { return; }
            sec = p; start = secStart(sec);
            row = (sizes[sec] - 1) / cols;
            if (row * cols + col >= sizes[sec]) { col = (sizes[sec] - 1) % cols; }   // the last row is short: the nearest tile
        }
    };
    auto down = [&](int steps) {
        for (int k = 0; k < steps; k++) {
            const int lastRow = (sizes[sec] - 1) / cols;
            if (row < lastRow) {
                row++;
                if (row * cols + col >= sizes[sec]) col = (sizes[sec] - 1) % cols;
                continue;
            }
            int n = nextNonEmpty(sec);
            if (n < 0) return;
            sec = n; start = secStart(sec); row = 0;
            if (col >= sizes[sec]) col = sizes[sec] - 1;
        }
    };
    switch (m) {
        case Left: return std::max(0, idx - 1);
        case Right: return std::min(total - 1, idx + 1);
        case Home: return 0;
        case End: return total - 1;
        case Up: up(1); break;
        case Down: down(1); break;
        case PageUp: up(4); break;
        case PageDown: down(4); break;
    }
    return std::clamp(start + row * cols + col, 0, total - 1);
}

// ---- does the radio fit the mode (never blocks: the caller greys the tile and shows the reason) ----
struct Radio { bool known = false; double minHz = 0, maxHz = 0, maxRateHz = 0; };   // known=false: no radio selected (a test signal, a file, a sound card)
struct ModeNeed { double minRateHz = 0, defMhz = 0; };                              // 0 = unknown
struct Fit { bool ok = true; std::string reason; };
inline std::string msps(double hz) {
    char b[32];
    snprintf(b, sizeof b, hz >= 1e7 || std::fabs(hz / 1e6 - std::round(hz / 1e6)) < 0.05 ? "%.0f" : "%.1f", hz / 1e6);
    return b;
}
inline Fit fit(const Radio& r, const ModeNeed& n) {
    Fit f;
    if (!r.known) return f;
    if (n.minRateHz > 0 && r.maxRateHz > 0 && r.maxRateHz + 1 < n.minRateHz) { f.ok = false; f.reason = "needs " + msps(n.minRateHz) + " Msps radio"; return f; }
    if (n.defMhz > 0 && r.maxHz > 0) {
        const double mhz = n.defMhz;
        if (mhz * 1e6 < r.minHz || mhz * 1e6 > r.maxHz) {
            char b[64];
            snprintf(b, sizeof b, mhz < 30 ? "radio does not reach %.3g MHz" : "radio does not reach %.0f MHz", mhz);
            f.ok = false; f.reason = b;
        }
    }
    return f;
}

}  // namespace modepick
