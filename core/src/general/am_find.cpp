// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/general/am_find.h"
#include "dect2/dsp/fftutil.h"
#include <algorithm>
#include <cmath>
#include <mutex>

namespace dect2 {

const char* amFindKindName(AmFindKind k) { return k == AmFindKind::Am ? "AM" : k == AmFindKind::Data ? "data" : k == AmFindKind::Ssb ? "SSB" : "carrier"; }

namespace {
constexpr double kFrameSec = 0.25, kForgetSec = 600, kMissSec = 0.6;
constexpr double kShadowHz = 3500;
}

struct AmFinder::Impl {
    double rate = 0, centre = 0, bin = 0;
    AmFindConfig cfg;
    int N = 0;
    std::unique_ptr<Fft> fft;
    std::vector<cf32> in, buf;
    std::vector<float> win, power, floorP;
    size_t have = 0;
    int nAvg = 0, wantAvg = 1;
    double secs = 0, rasterOff = 0;
    bool rasterKnown = false;
    struct Tr {
        double hz = 0; bool run = false; AmFindKind kind = AmFindKind::Carrier;
        double first = 0, last = 0, onSince = 0; int seen = 0, mod = 0, dataHits = 0, ssbHits = 0;
        float snr = 0, line = 0, bw = 0; bool active = false;
    };
    std::vector<Tr> tr;
    mutable std::mutex mu;
    std::vector<AmFound> table;

    bool configure(double r, double c, const AmFindConfig& conf) {
        if (r < 20e3) return false;
        rate = r; centre = c; cfg = conf;
        int bits = 10;
        while (r / (1 << bits) > 40 && bits < 19) bits++;
        N = 1 << bits; bin = r / N;
        fft = std::make_unique<Fft>(N);
        in.assign((size_t)N, cf32(0, 0)); buf.resize((size_t)N); win.resize((size_t)N); power.assign((size_t)N, 0.f); floorP.assign((size_t)N, 0.f);
        for (int i = 0; i < N; i++) win[(size_t)i] = 0.5f - 0.5f * (float)std::cos(2 * M_PI * i / N);
        wantAvg = std::max(1, (int)std::lround(kFrameSec * r / (N / 2.0)));
        reset();
        return true;
    }
    void reset() {
        have = 0; nAvg = 0; secs = 0; tr.clear(); rasterOff = 0; rasterKnown = false;
        std::fill(power.begin(), power.end(), 0.f);
        std::lock_guard<std::mutex> lk(mu); table.clear();
    }
    void feed(const cf32* x, size_t n) {
        if (!fft) return;
        while (n) {
            const size_t t = std::min(n, (size_t)N - have);
            std::copy(x, x + t, in.begin() + (std::ptrdiff_t)have);
            have += t; x += t; n -= t;
            if (have == (size_t)N) {
                for (int i = 0; i < N; i++) { const cf32 v = in[(size_t)i]; buf[(size_t)i] = std::isfinite(v.real() + v.imag()) ? v * win[(size_t)i] : cf32(0, 0); }
                fft->forward(buf.data());
                for (int k = 0; k < N; k++) power[(size_t)((k + N / 2) % N)] += std::norm(buf[(size_t)k]);
                std::copy(in.begin() + N / 2, in.end(), in.begin());
                have = (size_t)N / 2;
                secs += N / 2.0 / rate;
                if (++nAvg >= wantAvg) { evaluate(); nAvg = 0; std::fill(power.begin(), power.end(), 0.f); }
            }
        }
    }
    // Mean noise power per bin, local: the 25th percentile of each 32 kHz block (Wilson-Hilferty for the averaged chi-square), min over the neighbours
    void makeFloor() {
        const int K = std::max(1, nAvg);
        const double z = -0.6745;
        const double q = std::pow(1 - 1.0 / (9 * K) + z / (3 * std::sqrt((double)K)), 3.0);   // the 25th percentile over the mean
        const int bw = std::max(64, (int)(32e3 / bin));
        const int nb = (N + bw - 1) / bw;
        std::vector<float> blk((size_t)nb, 0.f), tmp;
        for (int b = 0; b < nb; b++) {
            const int a = b * bw, e = std::min(N, a + bw);
            tmp.assign(power.begin() + a, power.begin() + e);
            const size_t k = tmp.size() / 4;
            std::nth_element(tmp.begin(), tmp.begin() + (std::ptrdiff_t)k, tmp.end());
            blk[(size_t)b] = (float)(tmp[k] / q);
        }
        for (int b = 0; b < nb; b++) {
            float m = blk[(size_t)b];
            if (b > 0) m = std::min(m, blk[(size_t)b - 1]);
            if (b + 1 < nb) m = std::min(m, blk[(size_t)b + 1]);
            m = std::max(m, 1e-20f);
            for (int i = b * bw; i < std::min(N, (b + 1) * bw); i++) floorP[(size_t)i] = m;
        }
    }
    double band(int b0, int b1) const {
        b0 = std::max(0, b0); b1 = std::min(N, b1);
        if (b1 <= b0) return 0;
        double s = 0; for (int b = b0; b < b1; b++) s += power[(size_t)b];
        return s / (b1 - b0);
    }
    int hzBins(double hz) const { return (int)std::lround(hz / bin); }

    struct Pk { int b; double hz, line, floorV, lineDb, loDb, upDb, ext; bool am = false, sub = false, data = false; };

    void evaluate() {
        makeFloor();
        const int edge = (int)(rate * 0.04 / bin);
        const double onLin = std::pow(10.0, cfg.onDb / 10);
        const int ph = std::max(2, hzBins(60));
        std::vector<Pk> pk;
        for (int b = edge + ph; b < N - edge - ph; b++) {
            const float p = power[(size_t)b];
            if (p < floorP[(size_t)b] * onLin) continue;
            bool top = true;
            for (int j = -ph; j <= ph && top; j++) if (power[(size_t)(b + j)] > p) top = false;
            if (!top) { continue; }
            Pk k{}; k.b = b; k.hz = centre + (b - N / 2) * bin; k.floorV = floorP[(size_t)b];
            double line = 0; for (int j = -1; j <= 1; j++) line += power[(size_t)(b + j)];
            k.line = line / 3;
            k.lineDb = (float)(10 * std::log10(k.line / k.floorV));
            // a line must stand out of the bins just beside it too (a skirt of a bigger signal is not a line)
            const double side = 0.5 * (band(b - hzBins(1000), b - hzBins(300)) + band(b + hzBins(300), b + hzBins(1000)));
            if (k.line < side * std::pow(10.0, 0.6)) continue;
            const double lo = band(b - hzBins(4300), b - hzBins(300)), up = band(b + hzBins(300), b + hzBins(4300));
            k.loDb = 10 * std::log10(std::max(lo / k.floorV, 1e-3)); k.upDb = 10 * std::log10(std::max(up / k.floorV, 1e-3));
            pk.push_back(k);
        }
        std::sort(pk.begin(), pk.end(), [](const Pk& a, const Pk& c) { return a.line > c.line; });
        // sidebands, splatter, data pairs
        for (size_t i = 0; i < pk.size(); i++)
            for (size_t j = 0; j < i; j++) {
                const double d = std::fabs(pk[i].hz - pk[j].hz), ratioDb = 10 * std::log10(pk[j].line / pk[i].line);
                if (pk[j].sub) continue;
                if (d < 1500 && ratioDb < 3) { pk[i].data = pk[j].data = true; pk[i].sub = true; }   // two tones of about the same level
                else if (d < kShadowHz && ratioDb > 3) pk[i].sub = true;                                      // a tone of the modulation or its image
                else if (d < 12e3 && ratioDb > 30 && pk[i].lineDb < 16) pk[i].sub = true;                    // splatter
            }
        std::vector<std::pair<double, int>> seenNow;
        for (auto& k : pk) {
            if (k.sub && !k.data) continue;
            const bool modulated = std::min(k.loDb, k.upDb) >= 1.5 && std::fabs(k.loDb - k.upDb) < 8;
            Tr* t = nullptr; double best = 250;
            for (auto& c : tr) if (!c.run && std::fabs(c.hz - k.hz) < best) { best = std::fabs(c.hz - k.hz); t = &c; }
            if (!t) { tr.emplace_back(); t = &tr.back(); t->first = secs; t->onSince = secs; }
            t->hz = k.hz; t->run = false;
            if (!t->active) t->onSince = secs;
            t->active = true; t->last = secs; t->seen++;
            t->line = (float)k.lineDb;
            t->snr = (float)(k.lineDb - 10 * std::log10(3000.0 / bin));
            t->snr = (float)(10 * std::log10(k.line * 3.0 / (k.floorV * (3000.0 / bin) * 1.0)));
            if (k.data) t->dataHits++;
            if (modulated && !k.data) {
                t->mod++;
                // occupied width: the farthest 250 Hz cell either side that stays 3 dB over the floor
                float ext[2] = {0, 0};
                for (int s = 0; s < 2; s++)
                    for (int c = 0; c < 24; c++) {
                        const int a = hzBins(300 + c * 250.0) , e = hzBins(300 + (c + 1) * 250.0);
                        const double v = s ? band(k.b + a, k.b + std::max(e, a + 1)) : band(k.b - std::max(e, a + 1), k.b - a);
                        if (v > k.floorV * 2) ext[s] = (float)(300 + (c + 1) * 250.0); else if (c > 1 + (int)ext[s] / 250 + 2) break;
                    }
                t->bw = std::max(t->bw * 0.8f, ext[0] + ext[1]); if (t->bw < ext[0] + ext[1]) t->bw = ext[0] + ext[1];
            }
            t->kind = t->dataHits >= 2 ? AmFindKind::Data : (t->mod >= 2 && t->snr >= cfg.minAmSnrDb) ? AmFindKind::Am : AmFindKind::Carrier;
        }
        // sideband energy without a line: SSB. 100 Hz cells over the span, runs that no line explains
        {
            const int cb = std::max(1, hzBins(100)), nc = N / cb;
            std::vector<char> hot((size_t)nc, 0);
            std::vector<double> ex((size_t)nc, 0);
            for (int c = 0; c < nc; c++) { ex[(size_t)c] = band(c * cb, (c + 1) * cb) / floorP[(size_t)(c * cb)]; hot[(size_t)c] = ex[(size_t)c] > 2.5; }
            const int ecell = (int)(rate * 0.04 / (cb * bin));
            for (int c = ecell; c < nc - ecell;) {
                if (!hot[(size_t)c]) { c++; continue; }
                int e = c, gap = 0, last = c;
                while (e < nc - ecell && gap <= 3) { if (hot[(size_t)e]) { last = e; gap = 0; } else gap++; e++; }
                const double wHz = (last - c + 1) * cb * bin;
                const int mid = (c + last) / 2 * cb + cb / 2;
                const double hz = centre + (mid - N / 2) * bin;
                c = last + 1;
                if (wHz < 1200 || wHz > 3600) continue;
                bool explained = false;
                for (const auto& k : pk) if (std::fabs(k.hz - hz) < wHz / 2 + 5000) explained = true;
                if (explained) continue;
                Tr* t = nullptr; double best = 1500;
                for (auto& q : tr) if (q.run && std::fabs(q.hz - hz) < best) { best = std::fabs(q.hz - hz); t = &q; }
                if (!t) { tr.emplace_back(); t = &tr.back(); t->run = true; t->first = secs; t->onSince = secs; t->kind = AmFindKind::Ssb; }
                if (!t->active) t->onSince = secs;
                t->hz = hz; t->active = true; t->last = secs; t->seen++; t->bw = (float)wHz;
                t->line = 0; t->snr = (float)(10 * std::log10(std::max(1.0, ex[(size_t)mid / cb]))) ;
            }
        }
        for (auto& t : tr) if (secs - t.last > kMissSec) t.active = false;
        tr.erase(std::remove_if(tr.begin(), tr.end(), [&](const Tr& t) { return secs - t.last > kForgetSec || (t.seen < 3 && secs - t.last > 5); }), tr.end());
        fitRaster();
        std::vector<AmFound> out;
        for (const auto& t : tr) {
            if (t.seen < 3) continue;
            AmFound f; f.rawHz = t.hz; f.kind = t.kind; f.snrDb = t.snr; f.lineDb = t.line; f.bandwidthHz = t.bw; f.active = t.active;
            f.firstSec = t.first; f.lastSec = t.last; f.activeSec = t.active ? secs - t.onSince : 0; f.continuous = t.active && f.activeSec >= cfg.continuousSec;
            f.hz = t.hz;
            if (cfg.rasterHz > 0 && !t.run) {
                const double off = rasterKnown ? rasterOff : 0, r = cfg.rasterHz;
                const double m = std::round((t.hz - off) / r) * r + off;
                if (std::fabs(t.hz - m) <= cfg.rasterTolHz) { f.hz = std::round((t.hz - off) / r) * r; f.onRaster = true; }
            }
            out.push_back(f);
        }
        std::sort(out.begin(), out.end(), [](const AmFound& a, const AmFound& b) { return a.snrDb > b.snrDb; });
        std::lock_guard<std::mutex> lk(mu);
        table = std::move(out);
    }
    // The radio's tuning error from the raster: circular mean of the strong lines' phase on the raster
    void fitRaster() {
        if (cfg.rasterHz <= 0) return;
        double cx = 0, cy = 0; int n = 0;
        for (const auto& t : tr) if (!t.run && t.kind == AmFindKind::Am && t.active && t.line > 20) { const double a = 2 * M_PI * t.hz / cfg.rasterHz; cx += std::cos(a); cy += std::sin(a); n++; }
        if (n < 3 || std::hypot(cx, cy) / n < 0.8) return;
        double off = std::atan2(cy, cx) / (2 * M_PI) * cfg.rasterHz;
        rasterOff = off; rasterKnown = true;
        // report as the fraction of the raster nearest zero
        const double r = cfg.rasterHz; rasterOff = off - r * std::round(off / r);
    }
};

AmFinder::AmFinder() : p_(std::make_unique<Impl>()) {}
AmFinder::~AmFinder() = default;
bool AmFinder::configure(double r, double c, const AmFindConfig& cfg) { return p_->configure(r, c, cfg); }
void AmFinder::reset() { p_->reset(); }
void AmFinder::feed(const cf32* x, size_t n) { p_->feed(x, n); }
std::vector<AmFound> AmFinder::found() const { std::lock_guard<std::mutex> lk(p_->mu); return p_->table; }
std::vector<AmFound> AmFinder::signals() const { auto v = found(); v.erase(std::remove_if(v.begin(), v.end(), [](const AmFound& f) { return f.kind != AmFindKind::Am; }), v.end()); return v; }
double AmFinder::rasterOffsetHz() const { return p_->rasterKnown ? p_->rasterOff : 0; }
double AmFinder::binHz() const { return p_->bin; }

// ---------------------------------------------------------------- auto tune

bool AmAutoTune::within(double a, double b) const { return std::fabs(a - b) <= cfg.matchHz; }
bool AmAutoTune::locked(double hz) const { for (double l : cfg.lockoutHz) if (within(l, hz)) return true; return false; }

double AmAutoTune::step(double now, const std::vector<AmFound>& s, double curHz) {
    const AmFound* curSig = nullptr;
    for (const auto& f : s) if (f.kind == AmFindKind::Am && curHz > 0 && within(f.hz, curHz)) curSig = &f;
    if (curSig && curSig->active) lastActive_ = now;
    const bool holding = curHz > 0 && (curSig && curSig->active ? true : now - lastActive_ < cfg.hangSec);
    const AmFound* best = nullptr; bool bestPrio = false;
    for (const auto& f : s) {
        if (f.kind != AmFindKind::Am || !f.active || f.continuous || f.snrDb < cfg.minSnrDb || locked(f.hz)) continue;
        bool prio = false; for (double p : cfg.priorityHz) if (within(p, f.hz)) prio = true;
        if (!best || (prio && !bestPrio) || (prio == bestPrio && f.snrDb > best->snrDb)) { best = &f; bestPrio = prio; }
    }
    if (!best) return 0;
    if (curHz > 0 && within(best->hz, curHz)) return 0;
    if (holding && !(bestPrio && !(curSig && [&] { for (double p : cfg.priorityHz) if (within(p, curSig->hz)) return true; return false; }()))) return 0;
    cur_ = best->hz; lastActive_ = now;
    return best->hz;
}

} // namespace dect2
