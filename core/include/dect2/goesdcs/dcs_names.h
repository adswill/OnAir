// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Platform names for the GOES / Meteosat DCS and HRDCP screens: a CSV table of platform addresses (the 8 hex digits the receiver shows),
// names, positions and agencies, so the reports and the platform list show a station name next to the address.
// CSV: one platform per line, "address,name,lat,lon,agency". Fields may be quoted ("a, b"). The address is 8 hex digits, optionally with 0x.
// A header line, lines starting with # and blank lines are skipped; lines with a bad address are counted and skipped.
#pragma once
#include <cstddef>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

namespace dect2::dcs {

struct StationName {
    std::string name;
    std::string agency;
    double lat = 0, lon = 0;
    bool hasPos = false;
};

// The address as the receiver writes it (8 hex digits, upper case), or "" when the text is not an address.
inline std::string normalizeAddressHex(const std::string& s) {
    std::string h = s;
    if (h.size() >= 2 && h[0] == '0' && (h[1] == 'x' || h[1] == 'X')) h = h.substr(2);
    if (h.size() != 8) return "";
    std::string o;
    for (char c : h) {
        if (c >= 'a' && c <= 'f') c = (char)(c - 'a' + 'A');
        if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F'))) return "";
        o.push_back(c);
    }
    return o;
}

// Splits one CSV line: commas separate fields, "" inside quotes is a quote, surrounding spaces are dropped.
inline std::vector<std::string> splitCsvLine(const std::string& line) {
    std::vector<std::string> out;
    std::string cur;
    bool quoted = false;
    for (size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (quoted) {
            if (c == '"') {
                if (i + 1 < line.size() && line[i + 1] == '"') { cur.push_back('"'); ++i; }
                else quoted = false;
            } else cur.push_back(c);
        } else if (c == '"') quoted = true;
        else if (c == ',') { out.push_back(cur); cur.clear(); }
        else if (c != '\r') cur.push_back(c);
    }
    out.push_back(cur);
    for (auto& f : out) {
        const size_t a = f.find_first_not_of(" \t");
        const size_t b = f.find_last_not_of(" \t");
        f = a == std::string::npos ? std::string() : f.substr(a, b - a + 1);
    }
    return out;
}

class StationNames {
public:
    // Replaces the table with the rows of the text. Returns false when no row is valid (the table is then left empty).
    bool loadText(const std::string& text) {
        std::map<std::string, StationName> m;
        skipped_ = 0;
        size_t pos = 0;
        if (text.compare(0, 3, "\xEF\xBB\xBF") == 0) pos = 3;   // UTF-8 byte order mark
        while (pos < text.size()) {
            size_t nl = text.find('\n', pos);
            if (nl == std::string::npos) nl = text.size();
            const std::string line = text.substr(pos, nl - pos);
            pos = nl + 1;
            if (line.empty() || line[0] == '#' || line.find_first_not_of(" \t\r") == std::string::npos) continue;
            const auto f = splitCsvLine(line);
            const std::string addr = normalizeAddressHex(f[0]);
            if (addr.empty()) {
                if (m.empty() && skipped_ == 0) continue;   // a header line before any data
                ++skipped_;
                continue;
            }
            StationName s;
            s.name = f.size() > 1 ? f[1] : std::string();
            if (s.name.empty()) { ++skipped_; continue; }
            if (f.size() > 3 && !f[2].empty() && !f[3].empty()) {
                char* e1 = nullptr;
                char* e2 = nullptr;
                const double la = std::strtod(f[2].c_str(), &e1);
                const double lo = std::strtod(f[3].c_str(), &e2);
                if (e1 && *e1 == 0 && e2 && *e2 == 0 && la >= -90 && la <= 90 && lo >= -180 && lo <= 180) { s.lat = la; s.lon = lo; s.hasPos = true; }
            }
            if (f.size() > 4) s.agency = f[4];
            m[addr] = s;   // a later row for the same address wins
        }
        if (m.empty()) return false;
        map_ = std::move(m);
        return true;
    }

    // The station for an address as the receiver writes it (8 hex digits), or nullptr.
    const StationName* find(const std::string& addressHex) const {
        const auto it = map_.find(normalizeAddressHex(addressHex));
        return it == map_.end() ? nullptr : &it->second;
    }

    // The name of an address, or the address itself when the table does not know it.
    std::string label(const std::string& addressHex) const {
        const StationName* s = find(addressHex);
        return s ? s->name : addressHex;
    }

    size_t size() const { return map_.size(); }
    size_t skipped() const { return skipped_; }

private:
    std::map<std::string, StationName> map_;
    size_t skipped_ = 0;
};

} // namespace dect2::dcs
