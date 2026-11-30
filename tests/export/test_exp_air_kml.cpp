// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Air-mode positions (VDL Mode 4, Inmarsat Aero, Iridium) leave as KML through dect2::xport::toKml: a two-point file has two placemarks,
// each with its own name, and the coordinates are written lon,lat.
#include "dect2/common/xmlmini.h"
#include "dect2/export/exporters.h"
#include "../common/test_util.h"
#include <string>

using namespace dect2::xport;

namespace {
size_t count(const std::string& s, const std::string& what) {
    size_t n = 0;
    for (size_t p = s.find(what); p != std::string::npos; p = s.find(what, p + what.size())) n++;
    return n;
}
}  // namespace

int main() {
    GeoPoint a; a.name = "ABC123"; a.lat = 54.5; a.lon = 25.25; a.hasAlt = true; a.altM = 10668;
    GeoPoint b; b.name = "DEF456"; b.lat = -33.5; b.lon = 151.25;
    const std::string k = toKml({a, b});
    CHECK(dect2::parseXml(k) != nullptr, "two-point KML is well-formed XML");
    CHECK(count(k, "<Placemark>") == 2, "one placemark per point: %s", k.c_str());
    CHECK(k.find("<name>ABC123</name>") != std::string::npos && k.find("<name>DEF456</name>") != std::string::npos, "each placemark keeps its name");
    CHECK(k.find("25.25,54.5") != std::string::npos, "first point written lon,lat");
    CHECK(k.find("151.25,-33.5") != std::string::npos, "second point written lon,lat, negative latitude kept");
    CHECK(count(k, "<LineString>") == 0, "points only: no line");
    return testSummary("exp_air_kml");
}
