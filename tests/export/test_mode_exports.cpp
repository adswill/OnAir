// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The per-mode export builders (core/src/export/mode_exports.cpp): headers, field values, CSV escaping, KML / GPX structure.
#include "dect2/common/xmlmini.h"
#include "dect2/export/mode_exports.h"
#include "../common/test_util.h"
#include <cmath>

using namespace dect2;
using namespace dect2::xport;

namespace {
size_t countOf(const std::string& s, const std::string& w) { size_t c = 0, p = 0; while ((p = s.find(w, p)) != std::string::npos) { c++; p += w.size(); } return c; }

void testAis() {
    AisVessel a; a.mmsi = 123456789; a.name = "MV <Test> & Co"; a.hasPos = true; a.lat = 25.2; a.lon = 55.3; a.sog = 12.5f; a.cog = 90; a.lastUtc = 1792232100;
    a.track = {{25.1, 55.2}, {25.2, 55.3}};
    AisVessel b; b.mmsi = 5; b.hasPos = false;
    GeoSet g = aisGeo({a, b});
    CHECK(g.points.size() == 1 && g.tracks.size() == 1, "ais: one point, one line (%zu, %zu)", g.points.size(), g.tracks.size());
    const std::string kml = toKml(g.points, g.tracks, "AIS");
    CHECK(parseXml(kml) != nullptr, "ais kml parses");
    CHECK(kml.find("123456789 MV &lt;Test&gt; &amp; Co") != std::string::npos, "ais kml name escaped");
    CHECK(countOf(kml, "<Placemark>") == 2 && countOf(kml, "<LineString>") == 1, "ais kml placemarks");
    const std::string gpx = toGpx(g.points, g.tracks, "AIS");
    CHECK(parseXml(gpx) != nullptr && gpx.find("<wpt lat=\"25.2\" lon=\"55.3\"") != std::string::npos && countOf(gpx, "<trkpt") == 2, "ais gpx");
}

void testRid() {
    RidDrone d; d.serial = "1581F4"; d.mac = "aa:bb"; d.hasPos = true; d.lat = 25.1; d.lon = 55.1; d.hasOperator = true; d.opLat = 25.0; d.opLon = 55.0; d.operatorId = "OP,1";
    d.viaBle = true; d.viaWifi = true;
    GeoSet g = ridGeo({d});
    CHECK(g.points.size() == 2 && g.points[1].name == "operator of 1581F4", "rid: drone and operator points");
    const Table t = ridTable({d});
    CHECK(t.cols.size() == t.rows[0].size(), "rid: row width matches header");
    const std::string csv = toCsv(t);
    CHECK(csv.rfind("address,via,serial", 0) == 0, "rid csv header");
    CHECK(csv.find("\"OP,1\"") != std::string::npos && csv.find("BLE+WiFi") != std::string::npos, "rid csv escaping and via");
}

void testAsterix() {
    AsterixTrack r; r.cat = 62; r.sac = 1; r.sic = 2; r.callsign = "UAE1"; r.hasPos = true; r.lat = 25; r.lon = 55; r.posReported = true; r.squawk = 7;
    CHECK(asterixTable({r}).cols.size() == asterixTable({r}).rows[0].size(), "asterix row width");
    CHECK(toCsv(asterixTable({r})).find(",0007,") != std::string::npos, "asterix squawk padded");
    CHECK(asterixGeo({r}).points.size() == 1, "asterix point");
    AsterixSource s; s.sac = 1; s.sic = 2;
    CHECK(asterixSourcesTable({s}).cols.size() == asterixSourcesTable({s}).rows[0].size(), "asterix sources row width");
}

void testSonde() {
    SondeInfo s; s.serial = "R1234567"; SondeTrackPoint p; p.lat = 50.5f; p.lon = 10.25f; p.altM = 1200; p.unixT = 1792232100; s.track.push_back(p);
    const Table t = sondeTrackTable(s);
    CHECK(t.rows.size() == 1 && t.rows[0][1] == "2026-10-17T10:15:00Z" && t.rows[0][2] == "50.5", "sonde point %s", t.rows[0][1].c_str());
    CHECK(toCsv(t).rfind("serial,time_utc,lat,lon,alt_m", 0) == 0, "sonde header");
}

void testHf() {
    AleEvent e; e.utc = 1792232100; e.dialHz = 7185000; e.from = "ABC"; e.to = "X, Y"; e.type = "Sounding"; e.amd = "say \"hi\"";
    const Table t = aleEventsTable({e});
    CHECK(t.cols.size() == t.rows[0].size(), "ale row width");
    const std::string csv = toCsv(t);
    CHECK(csv.find("\"X, Y\"") != std::string::npos && csv.find("\"say \"\"hi\"\"\"") != std::string::npos, "ale csv escaping");
    AleStation st; st.address = "ABC";
    CHECK(aleStationsTable({st}).cols.size() == aleStationsTable({st}).rows[0].size(), "ale stations width");

    hfb::Beacon b; b.name = "4U1UN"; b.khz = 14100;
    HfbState hs; hs.heard = true; hs.snr = 12;
    const Table bt = hfbBeaconTable({b}, {hs});
    CHECK(bt.rows.size() == 1 && bt.cols.size() == bt.rows[0].size() && bt.rows[0][4] == "1", "hfb row");
    CHECK(hfbBeaconTable({b}, {}).rows[0][4] == "0", "hfb row without state");
    HfbHistPt h; h.t = 1792232100; h.heard = 0;
    const Table ht = hfbHistoryTable(b, {h});
    CHECK(ht.rows[0][3] == "0" && ht.rows[0][4].empty(), "hfb history not heard has no snr");
}

void testMisc() {
    BganCarrierRow c; c.freqHz = 1525e6; c.kind = 1; c.state = 9; c.bearer = "P5";
    const Table t = bganTable({c});
    CHECK(t.rows[0][4] == "decoded" && t.rows[0][3] == "BGAN" && t.cols.size() == t.rows[0].size(), "bgan row (state clamped)");
    BganTelemetry bt; bt.network = "N"; bt.log = {"second", "first"};
    const std::string txt = bganText(bt);
    CHECK(txt.find("first\nsecond") != std::string::npos, "bgan log oldest first");
    X40Row r1, r2; r1.timeSec = 1; r1.kind = "a"; r2.timeSec = 2; r2.kind = "b";   // newest first in the panel
    const Table x = x40Table({r2, r1});
    CHECK(x.rows[0][1] == "a" && x.rows[1][1] == "b", "x40 oldest first");
    KawsChat k1, k2; k1.from = "A"; k1.text = "one"; k2.from = "B"; k2.text = "two";
    const std::string kt = kawsChatText({k2, k1});
    CHECK(kt.find("one") < kt.find("two"), "kaws oldest first");
    CHECK(bganTable({}).rows.empty() && toCsv(x40Table({})).find("time_s") == 0, "empty tables keep the header");
}
}  // namespace

int main() {
    testAis(); testRid(); testAsterix(); testSonde(); testHf(); testMisc();
    return testSummary("mode_exports");
}
