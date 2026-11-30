// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The CW zero beat (dect2/general/cw_zerobeat.h): the strongest tone in the passband, refined to a sub-bin frequency, and the retune that puts it on the pitch.
#include "dect2/general/cw_zerobeat.h"
#include <cmath>
#include <cstdio>
static int failures = 0;
#define CHECK(c, ...) do { if (!(c)) { failures++; std::printf("FAIL line %d: ", __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)
using namespace dect2;

// a DC-centred frame of noise at -90 dBFS with one tone of level dB at toneHz, shaped by the neighbours (leftDb, rightDb) when given
static std::vector<float> frame(size_t n, double binHz, double toneHz, float level, float leftDb = -43, float rightDb = -43) {
    std::vector<float> d(n);
    for (size_t i = 0; i < n; i++) d[i] = -90.f + (float)((i * 37) % 11) * 0.1f;
    if (level > -200) {
        const long c = (long)std::lround(toneHz / binHz + (double)n / 2);
        d[(size_t)c] = level; d[(size_t)c - 1] = leftDb; d[(size_t)c + 1] = rightDb;
    }
    return d;
}

int main() {
    const size_t n = 4096; const double binHz = 100;   // 100 Hz bins, a 400 kHz span at 4096 bins
    double out = 0;
    { auto d = frame(n, binHz, 700, -40); CHECK(cwPeakHz(d.data(), n, binHz, 450, 950, out) && std::fabs(out - 700) < 0.5, "symmetric peak at 700 Hz: %.2f", out); }
    { auto d = frame(n, binHz, 700, -40, -50, -42); CHECK(cwPeakHz(d.data(), n, binHz, 450, 950, out) && std::fabs(out - 733.3) < 1.0, "asymmetric neighbours move the vertex: %.2f", out); }
    { auto d = frame(n, binHz, -300, -40); CHECK(cwPeakHz(d.data(), n, binHz, -450, -150, out) && std::fabs(out + 300) < 0.5, "negative offset found: %.2f", out); }
    { auto d = frame(n, binHz, 0, -300); CHECK(!cwPeakHz(d.data(), n, binHz, -250, 250, out), "noise only: no tone"); }
    { auto d = frame(n, binHz, 1500, -40); CHECK(!cwPeakHz(d.data(), n, binHz, -250, 250, out), "a tone outside the passband is not chosen"); }
    { auto d = frame(n, binHz, 0, -40); CHECK(!cwPeakHz(d.data(), 2, binHz, -250, 250, out), "tiny frame"); }
    { auto d = frame(n, binHz, 0, -40); CHECK(!cwPeakHz(d.data(), n, binHz, 10, 60, out), "window of under three bins"); }
    // the retune: the capture centre is 2 kHz above the dial; a carrier 700 Hz above the centre goes to a channel 2700 Hz above the dial
    CHECK(std::fabs(cwZeroBeatChannelHz(700, 2000) - 2700) < 1e-9, "channel moves onto the carrier");
    { const double cap = 2000, peak = 700; const double newChan = cwZeroBeatChannelHz(peak, cap);
      const double carrierFromChannel = peak - (newChan - cap); CHECK(std::fabs(carrierFromChannel) < 1e-9, "after the retune the carrier is on the channel centre"); }
    if (failures) { std::printf("%d failure(s)\n", failures); return 1; }
    std::printf("cwzerobeat: all checks passed\n");
    return 0;
}
