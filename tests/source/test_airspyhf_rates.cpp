// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Airspy HF+ sample rate choice (airspyHfPickRate) on the firmware 6.0 list 1475, 1024, 768, 650, 512, 256, 192 ksps, and on the older list.
#include "dect2/source/airspyhf_rates.h"
#include <cstdio>

static int fails = 0;
#define CHECK(cond, ...) do { if (!(cond)) { fails++; std::fprintf(stderr, "FAIL line %d: ", __LINE__); std::fprintf(stderr, __VA_ARGS__); std::fprintf(stderr, "\n"); } } while (0)

int main() {
    const std::vector<uint32_t> v60 = {1475000, 1024000, 768000, 650000, 512000, 256000, 192000};   // unsorted on purpose
    const std::vector<uint32_t> v60Sorted = {192000, 256000, 512000, 650000, 768000, 1024000, 1475000};
    const std::vector<uint32_t> old = {912000, 768000, 456000, 384000, 256000, 192000};

    CHECK(airspyHfPickRate(v60, 100e3) == 192000, "100 kHz wanted: got %u", airspyHfPickRate(v60, 100e3));
    CHECK(airspyHfPickRate(v60, 192e3) == 192000, "192 kHz wanted");
    CHECK(airspyHfPickRate(v60, 200e3) == 256000, "200 kHz wanted: got %u", airspyHfPickRate(v60, 200e3));
    CHECK(airspyHfPickRate(v60, 600e3) == 650000, "600 kHz wanted: got %u", airspyHfPickRate(v60, 600e3));
    CHECK(airspyHfPickRate(v60, 768e3) == 768000, "768 kHz wanted: got %u", airspyHfPickRate(v60, 768e3));
    CHECK(airspyHfPickRate(v60, 800e3) == 1024000, "800 kHz wanted: got %u", airspyHfPickRate(v60, 800e3));
    CHECK(airspyHfPickRate(v60, 1.0e6) == 1024000, "1 MHz wanted: got %u", airspyHfPickRate(v60, 1.0e6));
    CHECK(airspyHfPickRate(v60, 1.475e6) == 1475000, "1.475 MHz wanted: got %u", airspyHfPickRate(v60, 1.475e6));
    CHECK(airspyHfPickRate(v60, 2.0e6) == 1475000, "above the top: the fastest rate, got %u", airspyHfPickRate(v60, 2.0e6));
    CHECK(airspyHfPickRate(v60, 768e3 * 1.0005) == 768000, "0.05 pct above a rate still picks it");
    CHECK(airspyHfPickRate(v60Sorted, 1.0e6) == airspyHfPickRate(v60, 1.0e6), "sorted and unsorted lists agree");
    CHECK(airspyHfPickRate(old, 900e3) == 912000, "old list: 900 kHz picks 912 kHz, got %u", airspyHfPickRate(old, 900e3));
    CHECK(airspyHfPickRate({}, 1.0e6) == 0, "no rates: 0");

    if (fails) { std::fprintf(stderr, "%d check(s) failed\n", fails); return 1; }
    std::printf("airspyhf_rates: all checks passed\n");
    return 0;
}
