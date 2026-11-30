// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The gain slider below 0 dB per radio: the range, and that a lower slider value never gives more gain.
#include "dect2/source/atten_map.h"
#include <cstdio>
#include <cstring>

using namespace dect2::atten;

static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

int main() {
    struct R { Radio r; const char* name; double lo, hi; };
    const R radios[] = {{Radio::SdrPlay, "SDRplay", 0, 119}, {Radio::HackRf, "HackRF", 0, 116}, {Radio::Perseus, "Perseus", 0, 30},
                        {Radio::AirspyR2, "Airspy R2/Mini", 0, 21}, {Radio::AirspyHfPlus, "Airspy HF+", 0, 48}, {Radio::Rx888, "RX888", -31.5, 90},
                        {Radio::Pluto, "PlutoSDR", -1, 73}, {Radio::BladeRf, "bladeRF", -15, 60}, {Radio::LimeSdr, "LimeSDR", 0, 73},
                        {Radio::Usrp, "USRP", 0, 76}, {Radio::RtlSdr, "RTL-SDR", 0, 49.6}};
    for (const R& x : radios) {
        CHECK(minDb(x.r) == x.lo, "%s range floor %g, want %g", x.name, minDb(x.r), x.lo);
        CHECK(minDb(x.r) <= 0, "%s floor above 0", x.name);
        double prev = -1e9;
        for (double d = minDb(x.r) - 10; d <= x.hi + 10; d += 0.5) {
            const double b = belowTopDb(x.r, d, x.hi);
            CHECK(b <= 0 && b >= minDb(x.r) - x.hi - 1e-9, "%s: %g dB maps to %g below top", x.name, d, b);
            CHECK(b >= prev, "%s: gain falls as the slider rises at %g dB", x.name, d);
            prev = b;
        }
    }
    CHECK(!hasAttenuator(Radio::RtlSdr) && hasAttenuator(Radio::Rx888), "attenuator flags");
    CHECK(strstr(note(Radio::RtlSdr), "external") != nullptr, "RTL note: %s", note(Radio::RtlSdr));

    // RX888: a lower slider value never gives a smaller attenuation; the setting is a floor; capped at 31.5 dB
    double prevAtt = 1e9;
    for (double d = -40; d <= 90; d += 0.5) {
        const double a = rx888AttDb(d, 0);
        CHECK(a >= 0 && a <= 31.5, "RX888 att %g at %g dB", a, d);
        CHECK(a <= prevAtt, "RX888 att grows as the slider rises at %g dB", d);
        prevAtt = a;
    }
    CHECK(rx888AttDb(-20, 0) == 20 && rx888AttDb(-20, 25) == 25 && rx888AttDb(10, 6) == 6 && rx888AttDb(-99, 0) == 31.5, "RX888 att values");
    CHECK(rx888IfSliderDb(-20) == 0 && rx888IfSliderDb(33) == 33, "RX888 IF gain stays at its lowest step below 0");

    // Pluto: -1 dB is reachable, nothing above what the radio reports
    CHECK(plutoGainDb(-5, -1, 73) == -1 && plutoGainDb(-1, -1, 73) == -1 && plutoGainDb(80, -1, 73) == 73 && plutoGainDb(20, -1, 73) == 20, "Pluto gain");
    if (fails) { printf("%d failed\n", fails); return 1; }
    printf("atten_map: ok\n");
    return 0;
}
