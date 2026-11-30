// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// General receiver, WFM through the FmReceiver: a stereo FM test signal with RDS (the FM mode's generator), left tone only, must give the pilot
// lock, a left/right separation above 20 dB and the station name; centred and 150 kHz off the dial; and the mono button leaves one channel's tone
// in both. With the stereo path off the receiver gives no stereo (the test pins the path).
#include "dect2/general/general_rx.h"
#include "dect2/general/general_tel.h"
#include "dect2/fm/fm_gen.h"
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>
#include "dect2/common/mathconst.h"
using namespace dect2;
using dect2::math::kPi;
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: " __VA_ARGS__); printf("\n"); fails++; } } while (0)

static double tonePow(const std::vector<float>& a, double f) {
    double c = 0, s = 0;
    for (size_t i = 0; i < a.size(); i++) { const double w = 2 * kPi * f * (double)i / 48000.0; c += a[i] * std::cos(w); s += a[i] * std::sin(w); }
    c *= 2.0 / std::max<size_t>(1, a.size()); s *= 2.0 / std::max<size_t>(1, a.size());
    return 0.5 * (c * c + s * s);
}

struct Res { double sepDb = 0; bool pilot = false, stereo = false; std::string ps; bool any = false; };

static Res run(double offHz, bool mono, bool path) {
    const double rate = 1e6;
    FmGenConfig gc;
    gc.rate = rate; gc.cnrDb = 50; gc.cfoHz = offHz; gc.leftHz = 1000; gc.rightAmp = 0; gc.leftAmp = 0.5f; gc.rds = true; gc.ps = "TESTFM  ";
    FmGenerator gen(gc);
    GeneralReceiver r;
    r.configure(rate);
    r.setSignalOffset(0);
    r.setSilent(true);
    r.setDemod(GenWfm);
    r.setWidthHz(180000);
    r.setSquelch(false, false, -100);
    r.setDeemphUs(50);
    r.setChannelOffsetHz(offHz);
    r.setWfmMono(mono);
    r.setWfmStereoPath(path);
    std::vector<float> L, R;
    r.setStereoTap([&](const float* l, const float* rr, size_t n) { L.insert(L.end(), l, l + n); R.insert(R.end(), rr, rr + n); });
    Res res;
    uint64_t seq = 0;
    std::vector<cf32> blk;
    for (int i = 0; i < 160; i++) {   // 8 s
        blk.clear();
        gen.generate(50000, blk);
        r.feed(blk.data(), blk.size());
        GeneralTelemetry t;
        if (r.telemetry(t, seq)) { seq = t.seq; res.pilot = t.wfmPilot; res.stereo = t.wfmStereo; if (!t.wfmPs.empty()) res.ps = t.wfmPs; }
    }
    res.any = !L.empty();
    if (L.size() > 4 * 48000) {
        const std::vector<float> l(L.begin() + 3 * 48000, L.end()), rr(R.begin() + 3 * 48000, R.end());
        res.sepDb = 10 * std::log10(tonePow(l, 1000) / std::max(1e-15, tonePow(rr, 1000)));
    }
    return res;
}

int main() {
    for (double off : {0.0, 150000.0}) {
        const Res a = run(off, false, true);
        printf("offset %.0f Hz: pilot %d stereo %d separation %.1f dB PS '%s'\n", off, a.pilot, a.stereo, a.sepDb, a.ps.c_str());
        CHECK(a.any, "offset %.0f: no stereo audio", off);
        CHECK(a.pilot && a.stereo, "offset %.0f: no pilot lock / stereo", off);
        CHECK(a.sepDb > 20, "offset %.0f: separation %.1f dB under 20", off, a.sepDb);
        CHECK(a.ps == "TESTFM  ", "offset %.0f: PS '%s'", off, a.ps.c_str());
    }
    const Res m = run(0, true, true);
    printf("mono forced: stereo %d separation %.1f dB\n", m.stereo, m.sepDb);
    CHECK(!m.stereo && !m.any, "mono forced still gave stereo");
    const Res off = run(0, false, false);
    CHECK(!off.any && !off.stereo, "stereo path off still gave stereo");
    printf(fails ? "FAILED\n" : "OK\n");
    return fails ? 1 : 0;
}
