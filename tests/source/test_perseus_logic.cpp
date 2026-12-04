// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The Perseus sample conversion (24-bit signed little-endian I/Q to float) and the attenuator steps, without a library or a radio.
#include "../../core/src/source/perseus_logic.h"
#include <cstdio>

using namespace dect2::native;

static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)


// a fake control layer that counts every write
struct FakeCtl {
    int att = 0, adc = 0, tune = 0, lastAtt = -1;
    int set_adc(int*, int, int) { adc++; return 0; }
    int set_attenuator_n(int*, int step) { att++; lastAtt = step; return 0; }
    int set_ddc_center_freq(int*, double, int) { tune++; return 0; }
};
int main() {
    // #746: every stream buffer size fits libperseus's bulk limit and is whole USB packets and whole samples (36864 failed at every start on Linux)
    for (const uint32_t b : kPerseusBufTries) CHECK(b <= kPerseusMaxBulkBytes && b % 1020 == 0 && b % 6 == 0, "buffer size %u", (unsigned)b);
    // I = 0x000001 (+1), Q = 0xFFFFFF (-1); I = 0x7FFFFF (max), Q = 0x800000 (min); I = 0x400000 (+0.5), Q = 0xC00000 (-0.5); a half sample left over
    const uint8_t in[] = {0x01, 0x00, 0x00, 0xFF, 0xFF, 0xFF,
                          0xFF, 0xFF, 0x7F, 0x00, 0x00, 0x80,
                          0x00, 0x00, 0x40, 0x00, 0x00, 0xC0,
                          0x12, 0x34, 0x56};
    float out[8] = {0};
    const size_t n = perseusConvert(in, sizeof in, out);
    CHECK(n == 3, "sample count %zu", n);
    const float lsb = 1.0f / 8388608.0f;
    CHECK(out[0] == lsb, "I +1: %g", out[0]);
    CHECK(out[1] == -lsb, "Q -1: %g", out[1]);
    CHECK(out[2] == 8388607.0f / 8388608.0f, "I max: %g", out[2]);
    CHECK(out[3] == -1.0f, "Q min: %g", out[3]);
    CHECK(out[4] == 0.5f, "I +0.5: %g", out[4]);
    CHECK(out[5] == -0.5f, "Q -0.5: %g", out[5]);
    CHECK(out[6] == 0.0f, "nothing written past the last whole sample");
    CHECK(perseusConvert(in, 5, out) == 0, "less than one sample");
    CHECK(perseusAttStep(30) == 0 && perseusAttStep(100) == 0, "top of the slider is 0 dB");
    CHECK(perseusAttStep(20) == 1 && perseusAttStep(10) == 2 && perseusAttStep(0) == 3 && perseusAttStep(-5) == 3, "steps");
    CHECK(perseusAttStep(24) == 1 && perseusAttStep(14) == 2, "rounding");
    CHECK(perseusAttFromOption("0") == 0 && perseusAttFromOption("10") == 1 && perseusAttFromOption("20") == 2 && perseusAttFromOption("30") == 3, "attenuator setting");
    CHECK(perseusAttFromOption("") == 0 && perseusAttFromOption("x") == 0, "unknown setting is no attenuation");
    {   // #746: AM below 41 MHz, many retunes and Auto gain cycles with a fixed attenuator setting: one attenuator write, one tune, no more
        FakeCtl ctl; PerseusRegs regs; int dev = 0;
        const int att = perseusAttFromOption("20");
        CHECK(regs.apply(ctl, &dev, att, 0, 0, 1.0e6 + 0.5e3, true, false) == 0, "start");
        for (int i = 0; i < 5000; i++) regs.apply(ctl, &dev, att, 0, 0, 1.0e6 + 0.5e3, true, true);   // Auto gain / gain steps: the same settings again
        CHECK(ctl.att == 1 && ctl.lastAtt == 2, "attenuator written once for a fixed setting, got %d", ctl.att);
        CHECK(ctl.adc == 1 && ctl.tune == 1, "ADC and tune written once, got %d and %d", ctl.adc, ctl.tune);
        for (int i = 0; i < 100; i++) regs.apply(ctl, &dev, att, 0, 0, 9.5e6 + 9e3 * (i % 7), true, true);   // a scan: the tune moves, the attenuator does not
        CHECK(ctl.att == 1, "a retune does not touch the attenuator, got %d", ctl.att);
        regs.apply(ctl, &dev, perseusAttFromOption("10"), 0, 0, 9.5e6, true, true);
        CHECK(ctl.att == 2 && ctl.lastAtt == 1, "the setting changed: one more write, got %d", ctl.att);
    }
    printf(fails ? "perseus_logic: %d FAILED\n" : "perseus_logic: all passed\n", fails);
    return fails ? 1 : 0;
}
