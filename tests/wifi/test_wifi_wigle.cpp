// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Wi-Fi scan log as WigleWifi-1.4 CSV: preamble, columns, quoting, UTC time, auth words, fix or no fix.
#include "dect2/wifi/wigle_csv.h"
#include <string>
#include <vector>
using namespace dect2;
#include "../common/test_util.h"

static std::vector<std::string> lines(const std::string& s) {
    std::vector<std::string> v;
    size_t p = 0;
    while (p < s.size()) {
        size_t e = s.find('\n', p);
        if (e == std::string::npos) e = s.size();
        v.push_back(s.substr(p, e - p));
        p = e + 1;
    }
    return v;
}

int main() {
    // the time: epoch, a known 2023 instant, a leap day, one second before the epoch
    CHECK(wifi::wigleTime(0) == "1970-01-01 00:00:00", "epoch: %s", wifi::wigleTime(0).c_str());
    CHECK(wifi::wigleTime(1700000000) == "2023-11-14 22:13:20", "2023: %s", wifi::wigleTime(1700000000).c_str());
    CHECK(wifi::wigleTime(951782400) == "2000-02-29 00:00:00", "leap day: %s", wifi::wigleTime(951782400).c_str());
    CHECK(wifi::wigleTime(-1) == "1969-12-31 23:59:59", "before epoch: %s", wifi::wigleTime(-1).c_str());

    // the auth words
    CHECK(wifi::wigleAuthMode(0, false) == "[OPEN][ESS]", "open");
    CHECK(wifi::wigleAuthMode(4, false) == "[WPA2-PSK][ESS]", "wpa2 personal");
    CHECK(wifi::wigleAuthMode(4, true) == "[WPA2-EAP][ESS]", "wpa2 enterprise");
    CHECK(wifi::wigleAuthMode(6, false) == "[WPA3-SAE][ESS]", "wpa3");
    CHECK(wifi::wigleAuthMode(99, false).empty(), "unknown security is empty");

    // the file: a fix-less hidden-free row and a row with a fix, one with a comma and a quote in its name
    wifi::WigleRow a;
    a.bssid = "00:04:0E:12:34:56"; a.ssid = "Cafe, \"Wi-Fi\""; a.authMode = "[WPA2-PSK][ESS]";
    a.firstSeen = 1700000000; a.channel = 6; a.rssi = -61;
    wifi::WigleRow b;
    b.bssid = "10:20:30:40:50:60"; b.ssid = ""; b.authMode = "[OPEN][ESS]";
    b.firstSeen = 0; b.channel = 11; b.rssi = -80; b.hasFix = true; b.lat = 52.3702160; b.lon = 4.8951680; b.altM = 12.5; b.accM = 4.5;
    const std::string csv = wifi::toWigleCsv({a, b});
    const auto ls = lines(csv);
    CHECK(ls.size() == 4, "lines: %zu", ls.size());
    CHECK(ls.size() > 0 && ls[0].rfind("WigleWifi-1.4,", 0) == 0, "preamble: %s", ls.empty() ? "" : ls[0].c_str());
    CHECK(ls.size() > 1 && ls[1] == "MAC,SSID,AuthMode,FirstSeen,Channel,RSSI,CurrentLatitude,CurrentLongitude,AltitudeMeters,AccuracyMeters,Type", "columns");
    CHECK(ls.size() > 2 && ls[2] == "00:04:0E:12:34:56,\"Cafe, \"\"Wi-Fi\"\"\",[WPA2-PSK][ESS],2023-11-14 22:13:20,6,-61,0.0000000,0.0000000,0,0,WIFI",
          "no-fix row: %s", ls.size() > 2 ? ls[2].c_str() : "");
    CHECK(ls.size() > 3 && ls[3] == "10:20:30:40:50:60,,[OPEN][ESS],1970-01-01 00:00:00,11,-80,52.3702160,4.8951680,12.5,4.5,WIFI",
          "fix row: %s", ls.size() > 3 ? ls[3].c_str() : "");
    CHECK(csv.back() == '\n', "ends with a line break");

    // no networks: the preamble and the columns only
    CHECK(lines(wifi::toWigleCsv({})).size() == 2, "empty log is two lines");

    // best fix: the first fix taken while heard, then only a stronger level replaces it; no fix never changes it
    wifi::BestFix best;
    wifi::noteBestFix(best, -70, false, 1, 1, 1, 1);
    CHECK(!best.hasFix, "no fix: nothing stored");
    wifi::noteBestFix(best, -70, true, 52.0, 4.0, 10.0, 5.0);
    CHECK(best.hasFix && best.lat == 52.0 && best.rssi == -70, "first fix stored");
    wifi::noteBestFix(best, -75, true, 53.0, 5.0, 11.0, 6.0);
    CHECK(best.lat == 52.0, "weaker sighting keeps the stored position");
    wifi::noteBestFix(best, -60, false, 9.0, 9.0, 9.0, 9.0);
    CHECK(best.lat == 52.0, "sighting without a fix keeps it");
    wifi::noteBestFix(best, -60, true, 52.5, 4.5, 12.0, 3.0);
    CHECK(best.lat == 52.5 && best.lon == 4.5 && best.altM == 12.0 && best.accM == 3.0 && best.rssi == -60, "stronger sighting replaces it");
    wifi::noteBestFix(best, -60, true, 1.0, 1.0, 1.0, 1.0);
    CHECK(best.lat == 52.5, "equal level does not replace it");

    // the CSV row takes the best fix, and the accuracy column carries its error estimate
    WifiAp heard;
    heard.bssid = "AA:BB:CC:DD:EE:FF"; heard.ssid = "Lab"; heard.firstWall = 1700000000; heard.rssi = -55.0f; heard.heardOn = 1;
    const wifi::WigleRow br = wifi::wigleRowOf(heard, best);
    CHECK(br.hasFix && br.lat == 52.5 && br.accM == 3.0, "row takes the best fix");
    const auto bl = lines(wifi::toWigleCsv({br}));
    CHECK(bl.size() == 3 && bl[2] == "AA:BB:CC:DD:EE:FF,Lab,[OPEN][ESS],2023-11-14 22:13:20,1,-55,52.5000000,4.5000000,12.0,3.0,WIFI",
          "best-fix row: %s", bl.size() > 2 ? bl[2].c_str() : "");

    // a radio row turns into a Wigle row: the heard channel when the AP sent none, no fix means zeros
    WifiAp ap;
    ap.bssid = "AA:BB:CC:DD:EE:FF"; ap.ssid = "Lab"; ap.security = 4; ap.channel = 0; ap.heardOn = 1;
    ap.firstWall = 1700000000; ap.rssi = -55.4f;
    const wifi::WigleRow r = wifi::wigleRowOf(ap, wifi::BestFix());
    CHECK(r.channel == 1 && r.rssi == -55 && r.lat == 0 && r.lon == 0 && !r.hasFix, "row from AP without a fix");
    wifi::BestFix bf;
    wifi::noteBestFix(bf, -50, true, 52.5, 13.4, 34.0, 2.0);
    const wifi::WigleRow f = wifi::wigleRowOf(ap, bf);
    CHECK(f.lat == 52.5 && f.lon == 13.4 && f.altM == 34.0 && f.accM == 2.0 && f.hasFix, "row from AP with a fix");

    return fails ? 1 : 0;
}
