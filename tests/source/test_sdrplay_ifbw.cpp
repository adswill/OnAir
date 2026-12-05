// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// SDRplay IF filter choice: a narrow channel tuned off the radio's centre must lie inside the filter (issue #199).
#include "../../core/src/source/sdrplay_api_min.h"
#include <cstdio>
#include <string>
using namespace dect2::sdrplay;
static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++failures; } } while (0)
int main() {
    CHECK(ifBandwidth(150e3, 0, 1e6, 0) == BW_0_200);          // no offset: as before
    CHECK(ifBandwidth(150e3, 0, 1e6, 200e3) == BW_0_600);      // Meteor LRPT: 2 * (200 + 75) = 550 kHz -> 600 kHz
    CHECK(ifBandwidth(150e3, 0, 1e6, 200e3 + 3.5e3) == BW_0_600);   // Doppler and oscillator error stay inside
    CHECK(ifBandwidth(12.5e3, 0, 2e6, 50e3) == BW_0_200);      // 50 kHz offset narrow channel: unchanged
    CHECK(ifBandwidth(150e3, 0, 250e3, 200e3) == BW_0_200);    // never wider than the sample rate
    CHECK(ifBandwidth(150e3, 1.75e6, 2e6, 200e3) == BW_1_536); // an explicit filter request is kept
    {   // low-IF plans: the API centres the stream itself, so the plan holds the ADC rate, decimation and filter class
        const LowIfPlan a = lowIfPlan(450, 2e6, BW_0_200);
        CHECK(a.ifType == IF_0_450 && a.fsHz == 2e6 && a.decimation == 1 && a.bw == BW_0_200 && a.outRate == 2e6);
        CHECK(lowIfPlan(450, 2e6, BW_5_000).bw == BW_0_600);
        const LowIfPlan b = lowIfPlan(1620, 6e6, BW_0_200);
        CHECK(b.ifType == IF_1_620 && b.fsHz == 6e6 && b.bw == BW_1_536 && b.decimation == 1);
        const LowIfPlan c = lowIfPlan(2048, 1e6, BW_0_200);
        CHECK(c.ifType == IF_2_048 && c.fsHz == 8e6 && c.decimation == 8 && c.outRate == 1e6 && c.bw == BW_5_000);
        CHECK(lowIfPlan(2048, 10e3, BW_0_200).decimation == 32);       // never more than 32
        CHECK(lowIfPlan(0, 2e6, BW_0_200).ifType == IF_Zero);           // zero IF: not planned here
    }
    {   // the RSPdx's HDR filter follows the channel (issue #790): the narrowest that holds it, never wider than the sample rate
        CHECK(hdrBandwidth(12.5e3, 0, 2e6) == RspDx_HDRMODE_BW_0_200);
        CHECK(hdrBandwidth(300e3, 0, 2e6) == RspDx_HDRMODE_BW_0_500);
        CHECK(hdrBandwidth(1e6, 0, 2e6) == RspDx_HDRMODE_BW_1_200);
        CHECK(hdrBandwidth(1.6e6, 0, 8e6) == RspDx_HDRMODE_BW_1_700);
        CHECK(hdrBandwidth(1.6e6, 0, 1e6) == RspDx_HDRMODE_BW_0_500);   // not wider than the rate
        CHECK(hdrBandwidth(10e3, 450e3, 2e6) == RspDx_HDRMODE_BW_0_500);   // the app's filter counts
    }
    {   // an API older than 3.15 does not list the RSPdx-R2 (issue #790): the hint says to update it, and still says "lists none"
        const std::string old = noRadioHint(3.11f), cur = noRadioHint(3.15f);
        CHECK(old.find("3.15") != std::string::npos && old.find("lists none") != std::string::npos);
        CHECK(cur.find("3.15") == std::string::npos && cur.find("lists none") != std::string::npos);
    }
    return failures ? 1 : 0;
}
