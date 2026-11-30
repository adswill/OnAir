// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// NDB station list: a CSV the user imports (ident,freq_khz,lat,lon,name) and the match of heard beacons to it by ident and frequency.
// Pure text and arithmetic, no file or radio access. Header-only so the UI and the test share one copy.
#pragma once
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <string>
#include <vector>

namespace dect2 {

struct NdbStation {
    std::string ident;     // upper case
    double freqKhz = 0;
    double lat = 0, lon = 0;
    std::string name;
};

struct NdbHeard {
    std::string ident;     // as decoded; compared upper case
    double freqKhz = 0;
};

// A heard beacon within this of the listed frequency is the same beacon (kHz). The census offsets are estimates, so a little slack.
constexpr double kNdbMatchTolKhz = 1.0;

namespace ndbstations_detail {

inline std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace((unsigned char)s[a])) a++;
    while (b > a && std::isspace((unsigned char)s[b - 1])) b--;
    return s.substr(a, b - a);
}

inline std::string upper(std::string s) {
    for (char& c : s) c = (char)std::toupper((unsigned char)c);
    return s;
}

// One CSV line into trimmed fields. Double quotes group a field (commas inside it); "" inside quotes is one quote.
inline std::vector<std::string> splitCsv(const std::string& line) {
    std::vector<std::string> out;
    std::string cur;
    bool quoted = false;
    for (size_t i = 0; i < line.size(); i++) {
        const char c = line[i];
        if (quoted) {
            if (c != '"') cur += c;
            else if (i + 1 < line.size() && line[i + 1] == '"') { cur += '"'; i++; }
            else quoted = false;
        } else if (c == '"') {
            quoted = true;
        } else if (c == ',') {
            out.push_back(trim(cur));
            cur.clear();
        } else {
            cur += c;
        }
    }
    out.push_back(trim(cur));
    return out;
}

// True when the whole field is one finite number
inline bool number(const std::string& s, double& v) {
    if (s.empty()) return false;
    char* end = nullptr;
    v = std::strtod(s.c_str(), &end);
    return end == s.c_str() + s.size() && std::isfinite(v);
}

inline bool alnum(const std::string& s) {
    if (s.empty() || s.size() > 8) return false;
    for (char c : s) if (!std::isalnum((unsigned char)c)) return false;
    return true;
}

} // namespace ndbstations_detail

// The station list, one station per line. A first line whose frequency is not a number is the header and is skipped; so are blank
// lines and lines starting with '#'. Any other line that does not read (bad ident, frequency, latitude or longitude) is dropped and
// counted in *skipped. The name is optional and may hold commas inside double quotes.
inline std::vector<NdbStation> parseNdbStations(const std::string& text, size_t* skipped = nullptr) {
    using namespace ndbstations_detail;
    std::vector<NdbStation> out;
    size_t bad = 0;
    bool first = true;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t eol = text.find('\n', pos);
        if (eol == std::string::npos) eol = text.size();
        std::string line = text.substr(pos, eol - pos);
        pos = eol + 1;
        const std::string t = trim(line);
        if (t.empty() || t[0] == '#') continue;
        const std::vector<std::string> f = splitCsv(t);
        double khz = 0, lat = 0, lon = 0;
        const bool freqOk = f.size() >= 4 && number(f[1], khz);
        if (first && !freqOk) { first = false; continue; }   // the header line
        first = false;
        if (!freqOk || !number(f[2], lat) || !number(f[3], lon) || !alnum(f[0]) || khz <= 0 || lat < -90 || lat > 90 || lon < -180 || lon > 180) {
            bad++;
            continue;
        }
        NdbStation s;
        s.ident = upper(f[0]);
        s.freqKhz = khz;
        s.lat = lat;
        s.lon = lon;
        for (size_t i = 4; i < f.size(); i++) s.name += (i > 4 ? "," : "") + f[i];
        out.push_back(s);
    }
    if (skipped) *skipped = bad;
    return out;
}

// One flag per station: true when some heard beacon has the same ident and a frequency within tolKhz of the station's
inline std::vector<bool> matchNdbHeard(const std::vector<NdbStation>& st, const std::vector<NdbHeard>& heard, double tolKhz = kNdbMatchTolKhz) {
    using namespace ndbstations_detail;
    std::vector<bool> hit(st.size(), false);
    for (const NdbHeard& h : heard) {
        const std::string id = upper(h.ident);
        for (size_t i = 0; i < st.size(); i++)
            if (st[i].ident == id && std::fabs(st[i].freqKhz - h.freqKhz) <= tolKhz) hit[i] = true;
    }
    return hit;
}

} // namespace dect2
