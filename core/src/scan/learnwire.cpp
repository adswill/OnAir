// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/scan/learnwire.h"
#include <cmath>
#include <cstdio>
#include <fstream>

namespace dect2 {
namespace scan {

namespace {
std::string at(const std::string& dir, const std::string& file) { return dir.empty() ? file : dir + "/" + file; }
}  // namespace

std::string learnLocationKey(bool positionSet, double lat, double lon, int region) {
    char buf[48];
    if (positionSet && std::isfinite(lat) && std::isfinite(lon)) std::snprintf(buf, sizeof buf, "%.2f_%.2f", lat, lon);
    else std::snprintf(buf, sizeof buf, "region%d", region);
    return buf;
}

bool ScanLearn::save(const std::string& dir, const std::string& location, const std::string& serial) const {
    std::ofstream a(at(dir, Learn::fileName(location, serial)));
    if (!a) return false;
    learn.save(a, location, serial);
    std::ofstream b(at(dir, SpurDb::fileName(serial)));
    if (!b) return false;
    spurs.save(b, serial);
    return true;
}

bool ScanLearn::load(const std::string& dir, const std::string& location, const std::string& serial) {
    bool ok = false;
    std::ifstream a(at(dir, Learn::fileName(location, serial)));
    if (a) ok = learn.load(a, location, serial);
    std::ifstream b(at(dir, SpurDb::fileName(serial)));
    if (b) spurs.load(b, serial);
    return ok;
}

}  // namespace scan
}  // namespace dect2
