// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Wi-Fi scan log in the wardriving "WigleWifi-1.4" CSV layout: a preamble line, a column line, then one row per network.
// Pure: no GUI and no clock, the caller passes the rows. Numbers are locale-independent ('.' decimals, C locale).
#pragma once
#include "dect2/wifi/wifi_proto.h"
#include "dect2/wifi/wifi_tel.h"
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace dect2::wifi {

struct WigleRow {
    std::string bssid;           // "00:04:0E:12:34:56"
    std::string ssid;            // "" for a hidden network
    std::string authMode;        // "[WPA2-PSK][ESS]" (see wigleAuthMode)
    int64_t firstSeen = 0;       // unix seconds, written as UTC
    int channel = 0;
    int rssi = 0;                // the level the radio reports (dBFS here, not a calibrated dBm)
    bool hasFix = false;         // false: the position columns are written as 0
    double lat = 0, lon = 0;     // WGS-84 degrees
    double altM = 0;             // metres above the ellipsoid
    double accM = 0;             // horizontal error estimate (1 sigma), metres; 0 when not known
};

// The position a network was heard at: the first fix taken while it was heard, replaced by a fix taken on a stronger signal later
struct BestFix {
    bool hasFix = false;
    double lat = 0, lon = 0, altM = 0, accM = 0;
    float rssi = -200;           // the level the fix was taken at (dBFS)
};

// Call at each sighting with the current fix. Without a fix nothing changes; a fix replaces the stored one only when the level is stronger.
inline void noteBestFix(BestFix& b, float rssi, bool hasFix, double lat, double lon, double altM, double accM) {
    if (!hasFix) return;
    if (b.hasFix && rssi <= b.rssi) return;
    b.hasFix = true; b.lat = lat; b.lon = lon; b.altM = altM; b.accM = accM; b.rssi = rssi;
}

// Wigle's AuthMode text. ESS: an infrastructure network. Unknown security: empty.
inline std::string wigleAuthMode(int security, bool enterprise) {
    switch (security) {
        case Open:      return "[OPEN][ESS]";
        case Wep:       return "[WEP][ESS]";
        case Owe:       return "[OWE][ESS]";
        case Wpa:       return enterprise ? "[WPA-EAP][ESS]" : "[WPA-PSK][ESS]";
        case WpaWpa2:   return enterprise ? "[WPA-EAP][WPA2-EAP][ESS]" : "[WPA-PSK][WPA2-PSK][ESS]";
        case Wpa2:      return enterprise ? "[WPA2-EAP][ESS]" : "[WPA2-PSK][ESS]";
        case Wpa2Wpa3:  return enterprise ? "[WPA2-EAP][WPA3-EAP][ESS]" : "[WPA2-PSK][WPA3-SAE][ESS]";
        case Wpa3:      return enterprise ? "[WPA3-EAP][ESS]" : "[WPA3-SAE][ESS]";
        default:        return "";
    }
}

// One access point as a row, at the position it was heard at with the strongest signal (its best fix).
inline WigleRow wigleRowOf(const WifiAp& d, const BestFix& best) {
    WigleRow r;
    r.bssid = d.bssid;
    r.ssid = d.ssid;
    r.authMode = wigleAuthMode(d.security, d.enterprise);
    r.firstSeen = d.firstWall;
    r.channel = d.channel ? d.channel : d.heardOn;
    r.rssi = (int)std::lround(d.rssi);
    r.hasFix = best.hasFix;
    r.lat = best.hasFix ? best.lat : 0;
    r.lon = best.hasFix ? best.lon : 0;
    r.altM = best.hasFix ? best.altM : 0;
    r.accM = best.hasFix ? best.accM : 0;
    return r;
}

// "YYYY-MM-DD HH:MM:SS" in UTC, from unix seconds (proleptic Gregorian, no libc time calls)
inline std::string wigleTime(int64_t t) {
    int64_t days = t / 86400, rem = t % 86400;
    if (rem < 0) { rem += 86400; days--; }
    const int64_t z = days + 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const int64_t doe = z - era * 146097;
    const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const int64_t mp = (5 * doy + 2) / 153;
    const int64_t d = doy - (153 * mp + 2) / 5 + 1;
    const int64_t m = mp < 10 ? mp + 3 : mp - 9;
    const int64_t y = yoe + era * 400 + (m <= 2 ? 1 : 0);
    char b[32];
    snprintf(b, sizeof b, "%04lld-%02lld-%02lld %02lld:%02lld:%02lld", (long long)y, (long long)m, (long long)d,
             (long long)(rem / 3600), (long long)(rem / 60 % 60), (long long)(rem % 60));
    return b;
}

// A CSV field: quoted when it holds a comma, a quote or a line break, with quotes doubled inside
inline std::string wigleField(const std::string& s) {
    if (s.find_first_of(",\"\r\n") == std::string::npos) return s;
    std::string q = "\"";
    for (char c : s) { if (c == '"') q += "\"\""; else q += c; }
    return q + "\"";
}

inline std::string toWigleCsv(const std::vector<WigleRow>& rows) {
    std::string o = "WigleWifi-1.4,appRelease=OnAir,model=OnAir,release=,device=OnAir,display=OnAir,board=,brand=OnAir\n";
    o += "MAC,SSID,AuthMode,FirstSeen,Channel,RSSI,CurrentLatitude,CurrentLongitude,AltitudeMeters,AccuracyMeters,Type\n";
    for (const auto& r : rows) {
        char pos[112];
        snprintf(pos, sizeof pos, "%.7f,%.7f,%.1f,%.1f", r.lat, r.lon, r.altM, r.accM);
        o += r.bssid + "," + wigleField(r.ssid) + "," + wigleField(r.authMode) + "," + wigleTime(r.firstSeen) + ","
           + std::to_string(r.channel) + "," + std::to_string(r.rssi) + ",";
        o += r.hasFix ? std::string(pos) : std::string("0.0000000,0.0000000,0,0");
        o += ",WIFI\n";
    }
    return o;
}

}  // namespace dect2::wifi
