// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Mode search: strict word matching and ranking (modepick::score), checked on the real rows of app/ui/mode_table.cpp (read as text).
#include "../../app/ui/mode_picker_logic.h"
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <sstream>
using namespace modepick;
static int fails = 0;
static void check(bool ok, const char* w) { if (!ok) { printf("FAIL: %s\n", w); fails++; } }

struct Row { std::string name, head, desc; };
static std::vector<std::string> literals(const std::string& l) {
    std::vector<std::string> v;
    for (size_t i = 0; i < l.size(); i++) {
        if (l[i] != '"') continue;
        std::string s;
        for (i++; i < l.size() && l[i] != '"'; i++) { if (l[i] == '\\' && i + 1 < l.size()) i++; s += l[i]; }
        v.push_back(s);
    }
    return v;
}
static std::vector<Row> rows() {
    std::vector<Row> r;
    std::ifstream f("app/ui/mode_table.cpp");
    std::string line;
    while (std::getline(f, line)) {
        size_t i = 0;
        while (i < line.size() && line[i] == ' ') i++;
        if (i + 2 >= line.size() || line[i] != '{' || !std::isdigit((unsigned char)line[i + 1])) continue;
        const auto lit = literals(line);
        if (lit.size() < 4) continue;   // short rows have no keys
        Row x; x.name = lit[0]; x.desc = lit[1];
        x.head = lit[0] + " " + lit[3] + " " + (lit.size() >= 5 ? lit.back() : std::string()) + " " + squash(lit[0] + lit[3]);
        r.push_back(x);
    }
    return r;
}
static std::vector<std::string> search(const std::vector<Row>& r, const std::string& q) {
    std::vector<std::pair<int, std::string>> hit;
    for (const Row& x : r) { const int s = score(x.name, x.head, x.desc, q); if (s >= 0) hit.push_back({s, x.name}); }
    std::stable_sort(hit.begin(), hit.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    std::vector<std::string> o;
    for (auto& h : hit) o.push_back(h.second);
    return o;
}
static bool has(const std::vector<std::string>& v, const char* n) { return std::find(v.begin(), v.end(), n) != v.end(); }

int main() {
    const auto r = rows();
    check(r.size() > 100, "mode rows read");
    const auto ft8 = search(r, "ft8");
    check(!ft8.empty() && ft8[0] == "FT8", "ft8: FT8 is first");
    check(!has(ft8, "ADS-L") && !has(ft8, "DVB-SH") && !has(ft8, "ELT 121.5 MHz"), "ft8: ADS-L, DVB-SH and ELT are not listed");
    const auto ts = search(r, "time signal");
    check(!ts.empty() && has(ts, "Time signals"), "time signal: the time signal mode is found");
    check(!has(ts, "ADS-L") && !has(ts, "DVB-SH") && !has(ts, "ELT 121.5 MHz"), "time signal: unrelated modes are absent");
    check(search(r, "dcf77").size() >= 1 && has(search(r, "dcf77"), "Time signals"), "a keyword finds its mode");
    check(has(search(r, "adsb"), "ADS-B"), "adsb finds ADS-B");
    // single words
    check(score("FT8", "ft8 wsjt", "weak signal", "ft8") > score("Other", "other", "uses ft8 too", "ft8"), "head beats description");
    check(score("Alpha", "alpha beta12", "x", "8") < 0, "a digit is not found inside another word");
    check(score("Alpha", "alpha", "xcast", "c") < 0, "one character is not found inside a word");
    check(score("Alpha", "alpha", "x", "alp") >= 0 && score("Alpha", "alpha", "x", "lph") < 0, "prefix of a word yes, middle no");
    check(score("Alpha", "alpha", "the quick brown fox", "quick fox") >= 0 && score("Alpha", "alpha", "quick a b c d e fox", "quick fox") < 0, "description words must sit close");
    if (fails == 0) printf("mode search OK\n");
    return fails ? 1 : 0;
}
