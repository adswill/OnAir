// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The learned state's location key: it comes from the receiver position when that is set, else from the region setting, and two places never
// share a learn file.
#include "dect2/scan/learn.h"
#include "dect2/scan/learnwire.h"
#include <cmath>
#include <cstdio>
#include <string>

using namespace dect2::scan;

int main() {
    int fails = 0;
    auto check = [&](bool ok, const char* what) {
        std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
        if (!ok) fails++;
    };

    const std::string here = learnLocationKey(true, 52.2296, 21.0122, 3);
    check(here == "52.23_21.01", "a set position gives lat_lon rounded to 0.01 degree");
    check(here != "site", "the placeholder key is gone");
    check(learnLocationKey(false, 52.2296, 21.0122, 3) == "region3", "an unset position falls back to the region setting");
    check(learnLocationKey(false, 0, 0, 0) == "region0", "region 0 is a real key too");
    check(learnLocationKey(true, -33.8688, 151.2093, 1) == "-33.87_151.21", "southern and eastern positions keep their sign");
    check(learnLocationKey(true, NAN, 21.0, 2) == "region2", "a non-finite position falls back to the region");
    check(Learn::fileName(here, "SN1") != Learn::fileName(learnLocationKey(true, 48.85, 2.35, 3), "SN1"),
          "two places get two learn files");

    std::printf("%s: %d failure(s)\n", fails ? "FAILED" : "PASSED", fails);
    return fails ? 1 : 0;
}
