// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/specx/uplink_activity.h"
#include "dect2/dsp/fftutil.h"
#include <algorithm>
#include <cmath>

namespace dect2 {

const UplinkBand* uplinkBands(int& count) {
    static const UplinkBand k[] = {
        {"LTE 700 uplink (B28)", 703e6, 748e6},
        {"LTE 800 uplink (B20)", 832e6, 862e6},
        {"LTE 850 uplink (B5)", 824e6, 849e6},
        {"GSM 900 uplink", 880e6, 915e6},
        {"GSM 1800 uplink", 1710e6, 1785e6},
        {"PCS 1900 uplink (B2)", 1850e6, 1910e6},
        {"3G / LTE 2100 uplink (B1)", 1920e6, 1980e6},
        {"LTE 2600 uplink (B7)", 2500e6, 2570e6},
    };
    count = (int)(sizeof k / sizeof k[0]);
    return k;
}

UplinkSlotStats uplinkAnalyse(const std::vector<float>& db, double slotUs, double floorDb, const UplinkConfig& cfg) {
    UplinkSlotStats r;
    if (db.empty() || slotUs <= 0) return r;
    const double thr = floorDb + cfg.riseDb;
    const size_t gap = std::max<size_t>(1, (size_t)std::ceil(cfg.gapUs / slotUs));
    const size_t minLen = std::max<size_t>(1, (size_t)std::ceil(cfg.minUs / slotUs));
    size_t activeSlots = 0;
    double sumPow = 0;
    float peak = -200;
    size_t i = 0;
    const size_t n = db.size();
    while (i < n) {
        if (!(db[i] > thr)) { i++; continue; }
        size_t last = i, quiet = 0;
        size_t j = i + 1;
        for (; j < n; j++) {
            if (db[j] > thr) { last = j; quiet = 0; } else if (++quiet >= gap) break;
        }
        const size_t len = last - i + 1;
        if (len >= minLen) {
            r.bursts++;
            activeSlots += len;
            for (size_t k = i; k <= last; k++) { sumPow += std::pow(10.0, db[k] / 10); peak = std::max(peak, db[k]); }
        }
        i = last + 1;
    }
    r.dutyPct = 100.0 * (double)activeSlots / (double)n;
    if (r.bursts) { r.peakDb = peak; r.avgDb = (float)(10 * std::log10(sumPow / (double)activeSlots)); }
    return r;
}

namespace {
constexpr int kN = 256;   // FFT size: 25.6 us a frame at 10 Msps
constexpr size_t kHistory = 60;
}

struct UplinkActivityMeter::Impl {
    struct Band {
        UplinkBandStat st;
        size_t k0 = 0, k1 = 0;               // fftshifted bins [k0, k1)
        std::vector<float> cur, prev;        // slot levels of this and the last second
        double framePow = 0;                 // power summed over the frames of the slot so far
    };
    UplinkConfig cfg;
    double rate = 0, centre = 0;
    std::unique_ptr<Fft> fft;
    std::vector<float> win;
    double wsum2 = 1;
    std::vector<cf32> buf, work;
    size_t frameInSlot = 0, slotFrames = 1, slotsPerWindow = 1, slotsInWindow = 0;
    std::vector<Band> bands;
    double slot = 50;

    void setup() {
        bands.clear();
        buf.clear();
        frameInSlot = 0; slotsInWindow = 0;
        if (rate <= 0 || centre <= 0) return;
        fft = std::make_unique<Fft>(kN);
        win.resize(kN);
        double s = 0;
        for (int i = 0; i < kN; i++) { win[(size_t)i] = (float)(0.5 - 0.5 * std::cos(2 * M_PI * (i + 0.5) / kN)); s += win[(size_t)i]; }
        wsum2 = s * s;
        const double frameUs = 1e6 * kN / rate;
        slotFrames = std::max<size_t>(1, (size_t)std::lround(50.0 / frameUs));
        slot = frameUs * (double)slotFrames;
        slotsPerWindow = std::max<size_t>(1, (size_t)std::lround(1e6 / slot));
        const double binHz = rate / kN, usable = 0.45 * rate;   // the edges of the span roll off
        int nb = 0;
        const UplinkBand* tab = uplinkBands(nb);
        for (int b = 0; b < nb; b++) {
            const double lo = std::max(tab[b].loHz, centre - usable), hi = std::min(tab[b].hiHz, centre + usable);
            if (hi - lo < 8 * binHz) continue;
            Band bd;
            bd.st.name = tab[b].name; bd.st.loHz = lo; bd.st.hiHz = hi;
            bd.k0 = (size_t)std::lround((lo - centre) / binHz + kN / 2.0);
            bd.k1 = std::min<size_t>(kN, (size_t)std::lround((hi - centre) / binHz + kN / 2.0));
            if (bd.k1 < bd.k0 + 8) continue;
            bd.cur.reserve(slotsPerWindow + 8);
            bands.push_back(std::move(bd));
        }
    }

    void frame() {
        work.assign(buf.begin(), buf.begin() + kN);
        for (int i = 0; i < kN; i++) work[(size_t)i] *= win[(size_t)i];
        fft->forward(work.data());
        for (Band& bd : bands) {
            double p = 0;
            for (size_t k = bd.k0; k < bd.k1; k++) p += std::norm(work[(k + kN / 2) % kN]);   // fftshifted bin k -> FFT index
            bd.framePow += p / wsum2;
        }
        if (++frameInSlot < slotFrames) return;
        frameInSlot = 0;
        for (Band& bd : bands) {
            bd.cur.push_back((float)(10 * std::log10(std::max(1e-20, bd.framePow / (double)slotFrames))));
            bd.framePow = 0;
        }
        if (++slotsInWindow >= slotsPerWindow) { slotsInWindow = 0; endWindow(); }
    }

    void endWindow() {
        for (Band& bd : bands) {
            std::vector<float> all(bd.prev);
            all.insert(all.end(), bd.cur.begin(), bd.cur.end());
            const size_t q = all.size() / 10;
            std::nth_element(all.begin(), all.begin() + (long)q, all.end());
            const float floorDb = all[q];
            const UplinkSlotStats s = uplinkAnalyse(bd.cur, slot, floorDb, cfg);
            UplinkBandStat& st = bd.st;
            st.burstsPerSec = (double)s.bursts * (double)slotsPerWindow / (double)bd.cur.size();
            st.dutyPct = s.dutyPct; st.peakDb = s.peakDb; st.avgDb = s.avgDb; st.floorDb = floorDb;
            st.history.push_back((float)s.dutyPct);
            if (st.history.size() > kHistory) st.history.erase(st.history.begin());
            st.windows++;
            bd.prev.swap(bd.cur);
            bd.cur.clear();
        }
    }
};

UplinkActivityMeter::UplinkActivityMeter() : p_(new Impl) {}
UplinkActivityMeter::~UplinkActivityMeter() = default;

void UplinkActivityMeter::configure(double rateHz, double centreHz) {
    p_->rate = rateHz; p_->centre = centreHz;
    p_->setup();
}
void UplinkActivityMeter::setConfig(const UplinkConfig& c) { p_->cfg = c; }
bool UplinkActivityMeter::active() const { return !p_->bands.empty(); }
double UplinkActivityMeter::slotUs() const { return p_->slot; }

void UplinkActivityMeter::feed(const cf32* x, size_t n) {
    Impl& m = *p_;
    if (m.bands.empty()) return;
    for (size_t i = 0; i < n; i++) {
        const cf32 v = x[i];
        if (!std::isfinite(v.real()) || !std::isfinite(v.imag())) continue;
        m.buf.push_back(v);
        if ((int)m.buf.size() >= kN) { m.frame(); m.buf.clear(); }
    }
}

void UplinkActivityMeter::snapshot(std::vector<UplinkBandStat>& out) const {
    out.clear();
    for (const auto& b : p_->bands) out.push_back(b.st);
}

} // namespace dect2
