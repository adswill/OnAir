// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Cellular uplink activity meter on synthetic bursts. (1) Slot levels: 577 us bursts every 4.615 ms (one GSM slot of eight, duty 12.5 %) in
// noise are counted at 216.7 per second with a duty near 12.5 %; a 100 us spike is too short; a quiet band reads zero. (2) Through the FFT
// front end: the same pattern as a tone at 10 Msps inside GSM 900 uplink, a tone outside every uplink band is not counted, bands are
// picked from the span, and the meter is off with centre 0.
#include "dect2/specx/uplink_activity.h"
#include <cmath>
#include <complex>
#include <cstdio>
#include <random>
#include <string>
#include <vector>
using namespace dect2;
#include "../common/test_util.h"

int main() {
    {   // slot levels, 50 us slots, 3 s
        const double slotUs = 50;
        const size_t n = 60000;
        std::mt19937 rng(3);
        std::normal_distribution<float> g(0.f, 0.3f);
        std::vector<float> db(n);
        const double periodUs = 4615.4, burstUs = 577;
        for (size_t i = 0; i < n; i++) {
            const double t = (double)i * slotUs, ph = std::fmod(t, periodUs);
            db[i] = -60.f + g(rng) + (ph < burstUs ? 25.f : 0.f);
        }
        std::vector<float> win(db.begin(), db.begin() + 20000);   // 1 s
        const UplinkSlotStats s = uplinkAnalyse(win, slotUs, -60, UplinkConfig{});
        CHECK(std::fabs((double)s.bursts - 216.7) <= 3, "bursts %zu", s.bursts);
        CHECK(std::fabs(s.dutyPct - 12.5) <= 1.0, "duty %.2f", s.dutyPct);
        CHECK(s.peakDb > -40 && s.peakDb < -30, "peak %.1f", s.peakDb);
        CHECK(std::fabs(s.avgDb - (-35)) < 2, "avg %.1f", s.avgDb);
        std::vector<float> q(20000);
        for (auto& v : q) v = -60.f + g(rng);
        const UplinkSlotStats z = uplinkAnalyse(q, slotUs, -60, UplinkConfig{});
        CHECK(z.bursts == 0 && z.dutyPct == 0, "quiet bursts %zu duty %.2f", z.bursts, z.dutyPct);
        std::vector<float> sp(q);
        sp[1000] = sp[1001] = -30;   // 100 us
        CHECK(uplinkAnalyse(sp, slotUs, -60, UplinkConfig{}).bursts == 0, "a 100 us spike counted");
    }
    {   // through the FFT front end
        const double fs = 10e6, kPi = 3.14159265358979323846;
        std::mt19937 rng(11);
        std::normal_distribution<float> g(0.f, 0.01f / std::sqrt(2.f));
        auto run = [&](double centre, double toneHz, double seconds, std::vector<UplinkBandStat>& out) {
            UplinkActivityMeter m;
            m.configure(fs, centre);
            const size_t total = (size_t)(seconds * fs), chunk = 100000;
            std::vector<cf32> x(chunk);
            const double periodS = 0.0046154, burstS = 0.000577;
            for (size_t base = 0; base < total; base += chunk) {
                for (size_t i = 0; i < chunk; i++) {
                    const double t = (double)(base + i) / fs;
                    cf32 v(g(rng), g(rng));
                    if (std::fmod(t, periodS) < burstS) v += std::polar(0.1f, (float)(2 * kPi * toneHz * t));
                    x[i] = v;
                }
                m.feed(x.data(), chunk);
            }
            m.snapshot(out);
            return m.active();
        };
        std::vector<UplinkBandStat> st;
        CHECK(run(897.5e6, 2e6, 4.2, st), "meter not active in GSM 900 uplink");
        CHECK(st.size() == 1 && std::string(st[0].name) == "GSM 900 uplink", "bands %zu", st.size());
        if (!st.empty()) {
            CHECK(st[0].windows >= 3, "windows %llu", (unsigned long long)st[0].windows);
            CHECK(std::fabs(st[0].burstsPerSec - 216.7) <= 8, "bursts/s %.1f", st[0].burstsPerSec);
            CHECK(std::fabs(st[0].dutyPct - 12.5) <= 2.0, "duty %.2f", st[0].dutyPct);
            CHECK(st[0].peakDb > st[0].floorDb + 10, "peak %.1f floor %.1f", st[0].peakDb, st[0].floorDb);
            CHECK(st[0].history.size() >= 3, "history %zu", st[0].history.size());
        }
        // a tone at the same time, but the span (centre 950 MHz, 945.5 .. 954.5 usable) is in no uplink band
        std::vector<UplinkBandStat> none;
        CHECK(!run(950e6, 1e6, 0.5, none) && none.empty(), "bands outside the uplinks");
        // 1 GHz centre: no uplink band; centre 1.8 GHz: GSM 1800 uplink and PCS 1900 uplink are not both in 9 MHz
        UplinkActivityMeter m;
        m.configure(fs, 0);
        CHECK(!m.active(), "off with centre 0");
        m.configure(fs, 1780e6);
        std::vector<UplinkBandStat> s2;
        m.snapshot(s2);
        CHECK(s2.size() == 1 && std::string(s2[0].name) == "GSM 1800 uplink", "1780 MHz bands %zu", s2.size());
    }
    return testSummary("specx_uplink");
}
