// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// ANT+ session as Garmin TCX: the XML of two trackpoints, the UTC times and the sensor merge.
#include "dect2/ant/ant_tcx.h"
#include <cstdio>
#include <string>
#include <vector>
using namespace dect2;
#include "../common/test_util.h"

static int count(const std::string& s, const std::string& sub) {
    int n = 0;
    for (size_t p = s.find(sub); p != std::string::npos; p = s.find(sub, p + sub.size())) n++;
    return n;
}

int main() {
    // 1700000000 is 2023-11-14T22:13:20Z
    CHECK(tcx::isoUtc(1700000000) == "2023-11-14T22:13:20Z", "iso time %s", tcx::isoUtc(1700000000).c_str());
    CHECK(tcx::isoUtc(0) == "1970-01-01T00:00:00Z", "epoch %s", tcx::isoUtc(0).c_str());

    std::vector<tcx::Point> pts(2);
    pts[0].unixS = 1700000000; pts[0].hr = 120; pts[0].speedMs = 5.0;
    pts[1].unixS = 1700000002; pts[1].cadence = 85; pts[1].watts = 200;
    const std::string x = tcx::build(pts);

    CHECK(x.find("<?xml version=\"1.0\" encoding=\"UTF-8\"?>") == 0, "xml declaration");
    CHECK(x.find("TrainingCenterDatabase/v2\"") != std::string::npos, "TCX v2 namespace");
    CHECK(count(x, "<Trackpoint>") == 2 && count(x, "</Trackpoint>") == 2, "two trackpoints");
    CHECK(x.find("<Activity Sport=\"Other\">") != std::string::npos, "activity");
    CHECK(x.find("<Lap StartTime=\"2023-11-14T22:13:20Z\">") != std::string::npos, "lap start");
    CHECK(x.find("<TotalTimeSeconds>2</TotalTimeSeconds>") != std::string::npos, "total time");
    CHECK(x.find("<DistanceMeters>10.0</DistanceMeters>") != std::string::npos, "distance 5 m/s over 2 s");
    CHECK(x.find("<Time>2023-11-14T22:13:20Z</Time>") != std::string::npos, "time of point 1");
    CHECK(x.find("<Time>2023-11-14T22:13:22Z</Time>") != std::string::npos, "time of point 2");
    CHECK(x.find("<HeartRateBpm><Value>120</Value></HeartRateBpm>") != std::string::npos, "heart rate of point 1");
    CHECK(x.find("<ns3:Speed>5.000</ns3:Speed>") != std::string::npos, "speed TPX of point 1");
    CHECK(count(x, "<HeartRateBpm>") == 1, "point 2 has no heart rate");
    CHECK(x.find("<Cadence>85</Cadence>") != std::string::npos, "cadence of point 2");
    CHECK(x.find("<ns3:Watts>200</ns3:Watts>") != std::string::npos, "watts TPX of point 2");
    CHECK(count(x, "<Extensions>") == 2, "one TPX extension per point with speed or power");

    // sensor history merged by whole second: heart rate at t+0 and t+1, a speed profile at t+1 (km/h sent as m/s)
    AntDevice hr; hr.type = ant::HeartRate; hr.firstWall = 1700000000; hr.firstSec = 0; hr.history = {{0, 120}, {1.4, 121}};
    AntDevice spd; spd.type = ant::BikeSpeed; spd.firstWall = 1700000000; spd.firstSec = 0; spd.history = {{1.2, 36}};
    const std::vector<tcx::Point> m = tcx::pointsOf({hr, spd});
    CHECK(m.size() == 2, "merged points %zu", m.size());
    if (m.size() == 2) {
        CHECK(m[0].unixS == 1700000000 && m[0].hr == 120, "first second heart rate");
        CHECK(m[1].unixS == 1700000001 && m[1].hr == 121 && m[1].speedMs > 9.99 && m[1].speedMs < 10.01, "second second merge (36 km/h = 10 m/s)");
    }

    printf(fails ? "anttcx: %d FAILED\n" : "anttcx: all passed\n", fails);
    return fails ? 1 : 0;
}
