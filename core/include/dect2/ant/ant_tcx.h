// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// ANT+ session as a Garmin TCX file (TrainingCenterDatabase v2): one activity, one lap, one track. Pure: no GUI, no files.
#pragma once
#include "ant_tel.h"
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

namespace dect2::tcx {

// One trackpoint. A value at -1 is left out of the file.
struct Point {
    int64_t unixS = 0;           // UTC unix seconds
    int hr = -1;               // HeartRateBpm
    int cadence = -1;          // Cadence, rpm
    double speedMs = -1;       // TPX Speed, m/s
    int watts = -1;            // TPX Watts
};

// 2026-11-30T10:00:00Z
inline std::string isoUtc(int64_t t) {
    int64_t days = t / 86400, secs = t % 86400;
    if (secs < 0) { secs += 86400; days--; }
    // civil date from a day count (proleptic Gregorian)
    const int64_t z = days + 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const int64_t doe = z - era * 146097;
    const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t y = yoe + era * 400;
    const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const int64_t mp = (5 * doy + 2) / 153;
    const int64_t d = doy - (153 * mp + 2) / 5 + 1;
    const int64_t m = mp < 10 ? mp + 3 : mp - 9;
    if (m <= 2) y++;
    char b[40];
    snprintf(b, sizeof b, "%04lld-%02lld-%02lldT%02lld:%02lld:%02lldZ", (long long)y, (long long)m, (long long)d,
             (long long)(secs / 3600), (long long)(secs / 60 % 60), (long long)(secs % 60));
    return b;
}

inline std::string num(double v, int dec) {
    char b[32];
    snprintf(b, sizeof b, "%.*f", dec, v);
    return b;
}

// The file. Points must be in time order. Distance is the speed integrated over the time between points.
inline std::string build(const std::vector<Point>& pts) {
    std::string x = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<TrainingCenterDatabase xmlns=\"http://www.garmin.com/xmlschemas/TrainingCenterDatabase/v2\""
        " xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\""
        " xmlns:ns3=\"http://www.garmin.com/xmlschemas/ActivityExtension/v2\""
        " xsi:schemaLocation=\"http://www.garmin.com/xmlschemas/TrainingCenterDatabase/v2"
        " http://www.garmin.com/xmlschemas/TrainingCenterDatabasev2.xsd\">\n"
        "  <Activities>\n    <Activity Sport=\"Other\">\n";
    const std::string start = isoUtc(pts.empty() ? 0 : pts.front().unixS);
    const double total = pts.empty() ? 0 : (double)(pts.back().unixS - pts.front().unixS);
    double dist = 0;
    for (size_t i = 1; i < pts.size(); i++)
        if (pts[i - 1].speedMs >= 0) dist += pts[i - 1].speedMs * (double)(pts[i].unixS - pts[i - 1].unixS);
    x += "      <Id>" + start + "</Id>\n";
    x += "      <Lap StartTime=\"" + start + "\">\n";
    x += "        <TotalTimeSeconds>" + num(total, 0) + "</TotalTimeSeconds>\n";
    x += "        <DistanceMeters>" + num(dist, 1) + "</DistanceMeters>\n";
    x += "        <Intensity>Active</Intensity>\n";
    x += "        <TriggerMethod>Manual</TriggerMethod>\n";
    x += "        <Track>\n";
    for (const Point& p : pts) {
        x += "          <Trackpoint>\n";
        x += "            <Time>" + isoUtc(p.unixS) + "</Time>\n";
        if (p.hr >= 0) x += "            <HeartRateBpm><Value>" + std::to_string(p.hr) + "</Value></HeartRateBpm>\n";
        if (p.cadence >= 0) x += "            <Cadence>" + std::to_string(p.cadence) + "</Cadence>\n";
        if (p.speedMs >= 0 || p.watts >= 0) {
            x += "            <Extensions><ns3:TPX>";
            if (p.speedMs >= 0) x += "<ns3:Speed>" + num(p.speedMs, 3) + "</ns3:Speed>";
            if (p.watts >= 0) x += "<ns3:Watts>" + std::to_string(p.watts) + "</ns3:Watts>";
            x += "</ns3:TPX></Extensions>\n";
        }
        x += "          </Trackpoint>\n";
    }
    x += "        </Track>\n      </Lap>\n    </Activity>\n  </Activities>\n</TrainingCenterDatabase>\n";
    return x;
}

// Every sensor's history, merged by whole second (a later value in the same second replaces an earlier one).
// Heart rate, cadence (BikeCadence), speed (km/h from the speed profiles, sent as m/s) and power.
inline std::vector<Point> pointsOf(const std::vector<AntDevice>& devs) {
    std::map<int64_t, Point> by;
    for (const AntDevice& d : devs) {
        if (d.firstWall <= 0) continue;
        for (const AntSample& s : d.history) {
            const int64_t t = d.firstWall + (int64_t)std::floor(s.sec - d.firstSec);
            Point& p = by[t];
            p.unixS = t;
            if (d.type == ant::HeartRate) p.hr = (int)std::lround(s.value);
            else if (d.type == ant::BikeCadence) p.cadence = (int)std::lround(s.value);
            else if (d.type == ant::BikeSpeed || d.type == ant::BikeSpeedCadence || d.type == ant::StrideSdm) p.speedMs = s.value / 3.6;
            else if (d.type == ant::BikePower) p.watts = (int)std::lround(s.value);
        }
    }
    std::vector<Point> out;
    out.reserve(by.size());
    for (const auto& kv : by) out.push_back(kv.second);
    return out;
}

} // namespace dect2::tcx
