// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Custom noise source for the noise figure (Y-factor) meter: the ENR (excess noise ratio) of any source, either one value in dB or a small table of ENR
// against frequency in MHz (linear in dB between the points, held flat beyond the ends). Named sources are kept as text, one line each:
// "name|mhz:enr, mhz:enr" (a bare "enr" is one value at 0 MHz). Pure functions, no UI; the noise figure is NF = ENR - 10 log10(Y - 1), Y linear.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <mutex>
#include <string>
#include <vector>

namespace dect2::x40 {

struct EnrPoint { double mhz = 0; double enrDb = 0; };
struct NamedEnr { std::string name; std::vector<EnrPoint> points; };

// ENR (dB) at mhz from the points (sorted here by frequency); held flat outside the table. One point is a single value at every frequency; an empty table gives NaN.
inline double enrAt(std::vector<EnrPoint> pts, double mhz) {
    if (pts.empty()) return std::numeric_limits<double>::quiet_NaN();
    std::sort(pts.begin(), pts.end(), [](const EnrPoint& a, const EnrPoint& b) { return a.mhz < b.mhz; });
    if (mhz <= pts.front().mhz) return pts.front().enrDb;
    if (mhz >= pts.back().mhz) return pts.back().enrDb;
    for (size_t i = 1; i < pts.size(); i++) {
        if (mhz > pts[i].mhz) continue;
        const EnrPoint& a = pts[i - 1]; const EnrPoint& b = pts[i];
        const double span = b.mhz - a.mhz;
        return span <= 0 ? b.enrDb : a.enrDb + (b.enrDb - a.enrDb) * (mhz - a.mhz) / span;
    }
    return pts.back().enrDb;
}

// Noise figure (dB) from the source ENR (dB) and the Y-factor (linear, P_hot / P_cold): NF = ENR - 10 log10(Y - 1). NaN when Y <= 1 (no step).
inline double nfFromY(double enrDb, double yLinear) {
    const double v = yLinear - 1.0;
    if (!(v > 0)) return std::numeric_limits<double>::quiet_NaN();
    return enrDb - 10.0 * std::log10(v);
}

// One number in the whole text (blanks around it allowed), finite.
inline bool enrNumber(const std::string& t, double& v) {
    const char* b = t.c_str(); char* e = nullptr;
    v = std::strtod(b, &e);
    if (e == b) return false;
    while (*e == ' ' || *e == '\t') e++;
    return *e == '\0' && std::isfinite(v);
}

// "15" or "144:5.2, 433:5.4" (MHz:dB pairs, comma separated). Items that do not read are skipped.
inline std::vector<EnrPoint> parseEnrPoints(const std::string& s) {
    std::vector<EnrPoint> out;
    size_t i = 0;
    while (i <= s.size()) {
        size_t j = s.find(',', i);
        if (j == std::string::npos) j = s.size();
        const std::string item = s.substr(i, j - i);
        i = j + 1;
        const size_t c = item.find(':');
        EnrPoint p;
        const bool ok = c == std::string::npos ? enrNumber(item, p.enrDb)
                                               : enrNumber(item.substr(0, c), p.mhz) && enrNumber(item.substr(c + 1), p.enrDb) && p.mhz >= 0;
        if (ok) out.push_back(p);
    }
    return out;
}

// Points back to text in the same form: a single value at 0 MHz is written as the bare value.
inline std::string formatEnrPoints(const std::vector<EnrPoint>& v) {
    std::string s; char b[64];
    for (const EnrPoint& p : v) {
        if (!s.empty()) s += ", ";
        if (v.size() == 1 && p.mhz == 0) snprintf(b, sizeof b, "%.6g", p.enrDb);
        else snprintf(b, sizeof b, "%.6g:%.6g", p.mhz, p.enrDb);
        s += b;
    }
    return s;
}

// A name cannot hold the line or field separators: they become blanks, and the ends are trimmed.
inline std::string cleanEnrName(std::string n) {
    for (char& c : n) if (c == '|' || c == '\n' || c == '\r') c = ' ';
    const size_t a = n.find_first_not_of(' ');
    if (a == std::string::npos) return "";
    return n.substr(a, n.find_last_not_of(' ') - a + 1);
}

// The saved sources, one per line; lines without a name or without a valid point are skipped.
inline std::vector<NamedEnr> parseNamedEnr(const std::string& text) {
    std::vector<NamedEnr> out;
    size_t i = 0;
    while (i < text.size()) {
        size_t j = text.find('\n', i);
        if (j == std::string::npos) j = text.size();
        const std::string line = text.substr(i, j - i);
        i = j + 1;
        const size_t bar = line.find('|');
        if (bar == std::string::npos) continue;
        NamedEnr n; n.name = cleanEnrName(line.substr(0, bar)); n.points = parseEnrPoints(line.substr(bar + 1));
        if (!n.name.empty() && !n.points.empty()) out.push_back(n);
    }
    return out;
}

inline std::string formatNamedEnr(const std::vector<NamedEnr>& list) {
    std::string s;
    for (const NamedEnr& n : list) s += cleanEnrName(n.name) + "|" + formatEnrPoints(n.points) + "\n";
    return s;
}

// The noise source the meter reports against: the UI sets the points and the tuned frequency, the decoder reads them in fill().
struct NoiseSourceConfig { std::mutex mu; std::vector<EnrPoint> points; double tunedMHz = 0; };
NoiseSourceConfig& noiseSourceConfig();

} // namespace dect2::x40
