// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// DVB-C cable scan, pure parts: the European cable raster (centres 114 + 8 k MHz up to 858 MHz), the symbol rate and QAM pairs to try on each
// centre, and a plain text list of the channels found (frequency, symbol rate, QAM, programme names from the SDT) that the mode can load later.
// No radio and no decoder here: the scan loop feeds each try to the receiver and adds what locks.
#pragma once
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace dect2 {

struct CableChannel {
    double freqMhz = 0;                       // channel centre
    int symbolRateKbd = 0;                    // 6900 or 6875 kBd in practice
    int qam = 0;                              // 16, 32, 64, 128 or 256
    std::vector<std::string> programmes;      // service names from the SDT; empty until the decoder has read it
};

struct CableTry {
    double freqMhz;
    int symbolRateKbd;
    int qam;
};

// Raster centres from loMhz to hiMhz (inclusive) in steps of stepMhz: 114, 122, ... 858 for the default arguments
inline std::vector<double> dvbcRasterCentres(double loMhz = 114.0, double hiMhz = 858.0, double stepMhz = 8.0) {
    std::vector<double> out;
    if (!(stepMhz > 0) || !(hiMhz >= loMhz)) return out;
    const int n = (int)std::floor((hiMhz - loMhz) / stepMhz + 1e-9);
    for (int k = 0; k <= n; k++) out.push_back(loMhz + stepMhz * k);
    return out;
}

// Every (centre, symbol rate, QAM) combination to try, in frequency order, then symbol rate, then QAM
inline std::vector<CableTry> dvbcScanTries(const std::vector<double>& centres,
                                           const std::vector<int>& symbolRatesKbd = {6900, 6875},
                                           const std::vector<int>& qams = {64, 256}) {
    std::vector<CableTry> out;
    for (double f : centres)
        for (int s : symbolRatesKbd)
            for (int q : qams) out.push_back({f, s, q});
    return out;
}

// Text form of a channel list. One channel per line: frequency MHz, symbol rate kBd, QAM, programme names joined by '|'.
// Tabs, line breaks and '|' inside a programme name become spaces so the format stays one line per channel.
inline std::string dvbcScanListText(const std::vector<CableChannel>& list) {
    std::string s = "# OnAir SDR DVB-C scan list v1\n# frequency MHz, symbol rate kBd, QAM, programme names separated by |\n";
    char buf[64];
    for (const CableChannel& c : list) {
        snprintf(buf, sizeof buf, "%.3f\t%d\t%d\t", c.freqMhz, c.symbolRateKbd, c.qam);
        s += buf;
        for (size_t i = 0; i < c.programmes.size(); i++) {
            if (i) s += '|';
            for (char ch : c.programmes[i]) s += (ch == '\t' || ch == '\n' || ch == '\r' || ch == '|') ? ' ' : ch;
        }
        s += '\n';
    }
    return s;
}

// Parses the text written by dvbcScanListText. Blank and '#' lines are skipped, and so is any line whose frequency, symbol rate or QAM is bad.
inline std::vector<CableChannel> dvbcScanListParse(const std::string& text) {
    std::vector<CableChannel> out;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t eol = text.find('\n', pos);
        if (eol == std::string::npos) eol = text.size();
        std::string line = text.substr(pos, eol - pos);
        pos = eol + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;

        std::vector<std::string> f;
        size_t a = 0;
        while (true) {
            const size_t t = line.find('\t', a);
            f.push_back(line.substr(a, t == std::string::npos ? std::string::npos : t - a));
            if (t == std::string::npos) break;
            a = t + 1;
        }
        if (f.size() < 3) continue;

        char* end = nullptr;
        const double freq = strtod(f[0].c_str(), &end);
        if (end == f[0].c_str() || !std::isfinite(freq) || !(freq > 0)) continue;
        const long sr = strtol(f[1].c_str(), &end, 10);
        if (end == f[1].c_str() || sr < 1000 || sr > 10000) continue;
        const long q = strtol(f[2].c_str(), &end, 10);
        if (end == f[2].c_str() || !(q == 16 || q == 32 || q == 64 || q == 128 || q == 256)) continue;

        CableChannel c;
        c.freqMhz = freq;
        c.symbolRateKbd = (int)sr;
        c.qam = (int)q;
        if (f.size() > 3) {
            const std::string& names = f[3];
            size_t p = 0;
            while (p <= names.size()) {
                size_t bar = names.find('|', p);
                if (bar == std::string::npos) bar = names.size();
                if (bar > p) c.programmes.push_back(names.substr(p, bar - p));
                p = bar + 1;
            }
        }
        out.push_back(c);
    }
    return out;
}

// Writes the list to path through a temporary file and a rename, so a failed save leaves the previous list in place
inline bool dvbcScanListSave(const std::string& path, const std::vector<CableChannel>& list) {
    const std::string tmp = path + ".tmp";
    FILE* fp = fopen(tmp.c_str(), "wb");
    if (!fp) return false;
    const std::string s = dvbcScanListText(list);
    const bool wrote = fwrite(s.data(), 1, s.size(), fp) == s.size();
    const bool closed = fclose(fp) == 0;
    if (!wrote || !closed || std::rename(tmp.c_str(), path.c_str()) != 0) {
        std::remove(tmp.c_str());
        return false;
    }
    return true;
}

// Reads a list saved by dvbcScanListSave. False when the file cannot be opened; the list is then left unchanged.
inline bool dvbcScanListLoad(const std::string& path, std::vector<CableChannel>& list) {
    FILE* fp = fopen(path.c_str(), "rb");
    if (!fp) return false;
    std::string s;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, fp)) > 0) s.append(buf, n);
    fclose(fp);
    list = dvbcScanListParse(s);
    return true;
}

} // namespace dect2
