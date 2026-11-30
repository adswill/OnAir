// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/ale/ale_channels.h"
#include "dect2/ale/ale_rx.h"
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <mutex>

namespace dect2 {
namespace {

constexpr double kMinKhz = 1500, kMaxKhz = 30000;

bool safeLabelByte(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' || c == '.' || c == '-' || c == '/' || c == '(' || c == ')' || c == '+' || c == '_';
}

std::string escapeLabel(const std::string& s) {
    std::string out;
    for (unsigned char c : s) {
        if (safeLabelByte(c)) { out += (char)c; continue; }
        char b[4]; snprintf(b, sizeof b, "%%%02X", (unsigned)c); out += b;
    }
    return out;
}

std::string unescapeLabel(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '%' && i + 2 < s.size() && isxdigit((unsigned char)s[i + 1]) && isxdigit((unsigned char)s[i + 2])) {
            out += (char)strtol(s.substr(i + 1, 2).c_str(), nullptr, 16);
            i += 2;
        } else {
            out += s[i];
        }
    }
    return out;
}

std::mutex gMu;
std::vector<AleChannel> gActive;
bool gSet = false;

} // namespace

bool aleValidKhz(double khz) { return std::isfinite(khz) && khz >= kMinKhz && khz <= kMaxKhz; }

std::vector<AleChannel> aleDefaultChannels() {
    int n = 0;
    const AlePreset* p = alePresets(n);
    std::vector<AleChannel> v;
    for (int i = 0; i < n; i++) v.push_back(AleChannel{p[i].mhz * 1000.0, p[i].name, true});
    return v;
}

bool aleAddChannel(std::vector<AleChannel>& v, double khz, const std::string& label) {
    if (!aleValidKhz(khz)) return false;
    v.push_back(AleChannel{khz, label, true});
    return true;
}

void aleMoveChannel(std::vector<AleChannel>& v, size_t i, int dir) {
    if (i >= v.size()) return;
    if (dir < 0 && i > 0) std::swap(v[i], v[i - 1]);
    else if (dir > 0 && i + 1 < v.size()) std::swap(v[i], v[i + 1]);
}

std::string aleChannelsEncode(const std::vector<AleChannel>& v) {
    std::string out = "v1:";
    bool first = true;
    for (const AleChannel& c : v) {
        char b[32];
        snprintf(b, sizeof b, "%.3f,%d,", c.khz, c.on ? 1 : 0);
        if (!first) out += ';';
        first = false;
        out += b;
        out += escapeLabel(c.label);
    }
    return out;
}

std::vector<AleChannel> aleChannelsDecode(const std::string& s) {
    std::vector<AleChannel> v;
    if (s.rfind("v1:", 0) != 0) return v;
    size_t pos = 3;
    while (pos <= s.size()) {
        size_t end = s.find(';', pos);
        if (end == std::string::npos) end = s.size();
        const std::string rec = s.substr(pos, end - pos);
        pos = end + 1;
        const size_t c1 = rec.find(',');
        if (c1 == std::string::npos) continue;
        const size_t c2 = rec.find(',', c1 + 1);
        if (c2 == std::string::npos) continue;
        const std::string kh = rec.substr(0, c1), on = rec.substr(c1 + 1, c2 - c1 - 1);
        char* endp = nullptr;
        const double khz = strtod(kh.c_str(), &endp);
        if (endp == kh.c_str() || *endp != 0 || !aleValidKhz(khz)) continue;
        if (on != "0" && on != "1") continue;
        v.push_back(AleChannel{khz, unescapeLabel(rec.substr(c2 + 1)), on == "1"});
    }
    return v;
}

std::vector<double> aleScanOrderHz(const std::vector<AleChannel>& v) {
    std::vector<double> hz;
    for (const AleChannel& c : v) if (c.on) hz.push_back(c.khz * 1000.0);
    return hz;
}

void aleSetChannels(const std::vector<AleChannel>& v) {
    std::lock_guard<std::mutex> lk(gMu);
    gActive = v;
    gSet = true;
}

std::vector<AleChannel> aleActiveChannels() {
    std::lock_guard<std::mutex> lk(gMu);
    return gSet ? gActive : aleDefaultChannels();
}

std::vector<double> aleActiveHz() { return aleScanOrderHz(aleActiveChannels()); }

} // namespace dect2
