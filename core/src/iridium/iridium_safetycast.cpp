// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Iridium SafetyCast message layer (see the header for what is verified and what is inferred).
#include "dect2/iridium/iridium_safetycast.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>

namespace dect2 {
namespace {

bool digits(const std::string& s, size_t a, size_t n) {
    if (a + n > s.size()) return false;
    for (size_t i = a; i < a + n; i++) if (!std::isdigit((unsigned char)s[i])) return false;
    return true;
}
int num(const std::string& s, size_t a, size_t n) { return std::atoi(s.substr(a, n).c_str()); }

// D1D2 La D3D4D5 Lo at the start of s: latitude and longitude, limited to 90 / 180 degrees
bool latLon(const std::string& s, double& lat, double& lon, int& latD, int& lonD) {
    if (!digits(s, 0, 2) || !(s[2] == 'N' || s[2] == 'S') || !digits(s, 3, 3) || !(s[6] == 'E' || s[6] == 'W')) return false;
    latD = num(s, 0, 2); lonD = num(s, 3, 3);
    if (latD > 90 || lonD > 180) return false;
    lat = s[2] == 'S' ? -latD : latD;
    lon = s[6] == 'W' ? -lonD : lonD;
    return true;
}

bool parseAddress(IridiumSafetyCast& r) {
    const std::string& a = r.c3;
    char b[96];
    switch (r.c2) {
    case 0:
        r.areaKind = 0; r.area = "all ships";
        return a.empty() || (a.size() <= 2 && digits(a, 0, a.size()));
    case 31: {
        if (a.size() != 2 || !digits(a, 0, 2)) return false;
        const int n = num(a, 0, 2);
        if (n < 1 || n > 21) return false;
        r.areaKind = 1;
        snprintf(b, sizeof b, "NAVAREA/METAREA %02d", n);
        r.area = b;
        return true;
    }
    case 13: {
        if (a.size() != 4 || !digits(a, 0, 2)) return false;
        const int n = num(a, 0, 2);
        if (n < 1 || n > 21 || a[2] < 'A' || a[2] > 'Z' || (a[3] != 'A' && a[3] != 'L')) return false;
        r.areaKind = 2;
        snprintf(b, sizeof b, "coastal %02d %c %c", n, a[2], a[3]);
        r.area = b;
        return true;
    }
    case 4: case 34: {       // D1D2LaD3D4D5LoD6D7D8D9D10: south-west corner, extent north, extent east
        int la, lo;
        if (a.size() != 12 || !latLon(a, r.lat, r.lon, la, lo) || !digits(a, 7, 5)) return false;
        r.extLat = num(a, 7, 2); r.extLon = num(a, 9, 3);
        r.areaKind = 3;
        snprintf(b, sizeof b, "SW %02d%c %03d%c +%dN +%dE", la, a[2], lo, a[6], r.extLat, r.extLon);
        r.area = b;
        return true;
    }
    case 24: case 44: case 14: {   // D1D2LaD3D4D5LoR1R2R3: centre and radius in nautical miles
        int la, lo;
        if (a.size() != 10 || !latLon(a, r.lat, r.lon, la, lo) || !digits(a, 7, 3)) return false;
        r.radiusNm = num(a, 7, 3);
        r.areaKind = 4;
        snprintf(b, sizeof b, "%02d%c %03d%c r%d nm", la, a[2], lo, a[6], r.radiusNm);
        r.area = b;
        return true;
    }
    }
    return false;
}

const char* serviceName(int c2) {
    switch (c2) {
    case 0: return "all ships call";
    case 4: return "warning, rectangular area";
    case 13: return "coastal warning";
    case 14: return "distress alert relay";
    case 24: return "warning, circular area";
    case 31: return "NAVAREA/METAREA warning";
    case 34: return "SAR coordination, rectangle";
    case 44: return "SAR coordination, circle";
    }
    return "";
}

} // namespace

IridiumSafetyCast iridiumParseSafetyCast(const std::string& in) {
    IridiumSafetyCast r;
    // split the header tokens: C0 C1 C2 C3 C4 C5, separated by spaces or colons
    size_t p = 0;
    std::vector<std::string> tok;
    while (tok.size() < 6) {
        while (p < in.size() && (in[p] == ' ' || in[p] == ':')) p++;
        size_t e = p;
        while (e < in.size() && in[e] != ' ' && in[e] != ':' && in[e] != '\r' && in[e] != '\n') e++;
        if (e == p) break;
        tok.push_back(in.substr(p, e - p));
        p = e;
    }
    // all ships calls may omit C3 (five tokens), every other service has all six
    if (tok.size() == 5) tok.insert(tok.begin() + 3, "");
    if (tok.size() != 6) return r;
    if (tok[0].size() != 1 || !digits(tok[0], 0, 1) || tok[1].size() != 1 || tok[1][0] < '0' || tok[1][0] > '3') return r;
    if (tok[2].size() != 2 || !digits(tok[2], 0, 2) || tok[4].size() != 2 || !digits(tok[4], 0, 2) || tok[5].size() != 2 || !digits(tok[5], 0, 2)) return r;
    r.c0 = num(tok[0], 0, 1); r.c1 = num(tok[1], 0, 1); r.c2 = num(tok[2], 0, 2); r.c3 = tok[3]; r.c4 = num(tok[4], 0, 2); r.c5 = num(tok[5], 0, 2);
    if (!*serviceName(r.c2) || r.c5 != 0) return IridiumSafetyCast();
    if (!parseAddress(r)) return IridiumSafetyCast();
    // the end marker: NNNN closes the message, nothing but line ends after it
    size_t end = in.size();
    while (end > p && (in[end - 1] == '\r' || in[end - 1] == '\n' || in[end - 1] == ' ' || in[end - 1] == 0)) end--;
    if (end < p + 4 || in.compare(end - 4, 4, "NNNN") != 0) return IridiumSafetyCast();
    end -= 4;
    std::string text = in.substr(p, end - p);
    for (char c : text) if ((unsigned char)c < 0x20 && c != '\r' && c != '\n') return IridiumSafetyCast();
    for (char c : text) if ((unsigned char)c > 0x7e) return IridiumSafetyCast();
    while (!text.empty() && (text.front() == '\r' || text.front() == '\n' || text.front() == ' ')) text.erase(text.begin());
    while (!text.empty() && (text.back() == '\r' || text.back() == '\n' || text.back() == ' ')) text.pop_back();
    if (text.empty()) return IridiumSafetyCast();
    static const char* pr[] = {"routine", "safety", "urgency", "distress"};
    r.priority = pr[r.c1];
    r.service = serviceName(r.c2);
    r.text = text;
    r.test = text.find("TEST MESSAGE") != std::string::npos;
    r.valid = true;
    return r;
}

IridiumSafetyCast iridiumSafetyCastFromSbd(const IridiumSbd& sbd) {
    if (!sbd.valid || sbd.acars.valid || sbd.payload.size() < 12) return IridiumSafetyCast();
    std::string s(sbd.payload.begin(), sbd.payload.end());
    IridiumSafetyCast r = iridiumParseSafetyCast(s);
    // the message counter of the 0x10 header, the last three bytes of the SBD header
    if (r.valid && sbd.header.size() >= 3 && sbd.header[sbd.header.size() - 3] == 0x10) r.msgId = sbd.header.back();
    return r;
}

int iridiumSafetyCastIngest(std::vector<IridiumSafetyCastMsg>& list, uint64_t& serial, const IridiumIdaPacket& pk, const IridiumSbd& sbd, int64_t wall, size_t max) {
    const IridiumSafetyCast m = iridiumSafetyCastFromSbd(sbd);
    if (!m.valid) return 0;
    // the same message again (the service repeats it): same sequence number, service, address and text
    for (auto it = list.rbegin(); it != list.rend() && it - list.rbegin() < 100; ++it) {
        if (it->m.msgId == m.msgId && it->m.c2 == m.c2 && it->m.c3 == m.c3 && it->m.text == m.text) { it->repeats++; return 2; }
    }
    IridiumSafetyCastMsg e;
    e.serial = ++serial; e.time = pk.timeSec; e.freqHz = pk.freqHz; e.wall = wall; e.downlink = pk.downlink; e.m = m;
    list.push_back(e);
    if (list.size() > max) list.erase(list.begin());
    return 1;
}

std::vector<uint8_t> iridiumBuildSbdSafetyCast(int c1, int c2, const std::string& c3, int c4, const std::string& text, int msgId, bool colons) {
    char h[64];
    const char sep = colons ? ':' : ' ';
    snprintf(h, sizeof h, "0%c%d%c%02d%c%s%c%02d%c00\r\n", sep, c1, sep, c2, sep, c3.c_str(), sep, c4, sep);
    const std::string s = std::string(h) + text + "\r\nNNNN";
    std::vector<uint8_t> p = {0x76, 0x08, 0x20, 0x00, 0x00, 0x00, 0x00, 0x10, (uint8_t)std::min<size_t>(s.size(), 255), (uint8_t)msgId};
    p.insert(p.end(), s.begin(), s.end());
    return p;
}

} // namespace dect2
