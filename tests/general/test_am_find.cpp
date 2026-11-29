// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// AM signal finder: generated spans (MW 9/10 kHz, SW 5 kHz, airband 25 and 8.33 kHz with keyed-up carriers, an unknown raster) with AM carriers of
// different strengths and widths among SSB, data tones and birdies. Counts found / missed / false, classification, snapping, auto tune,
// a frequency offset, and the SNR sweep.
#include "dect2/general/am_find.h"
#include <cmath>
#include <cstdio>
#include <random>
#include <string>
#include <vector>

using namespace dect2;
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

static std::mt19937 rng(11);
static std::normal_distribution<float> gn(0, 1);

struct Voice {   // band-limited noise (moving average of white noise), real
    int taps; std::vector<float> h; size_t p = 0; float sum = 0; double gain;
    Voice(double rate, double bw) : taps(std::max(3, (int)(rate / bw * 2))), h((size_t)taps, 0.f) { gain = std::sqrt((double)taps); }
    float next() { const float v = gn(rng); sum += v - h[p]; h[p] = v; p = (p + 1) % (size_t)taps; return (float)(sum / gain); }
};
static float clip1(float v) { return std::min(1.f, std::max(-1.f, v)); }

struct Span {
    double rate, centre, noiseSigma; size_t n; double offsetHz = 0; std::vector<cf32> x;
    Span(double r, double c, double sec, double noiseDbfs) : rate(r), centre(c), n((size_t)(r * sec)), x(n, cf32(0, 0)) { noiseSigma = std::pow(10.0, noiseDbfs / 20) * 0.7071; }
    double amp(double snr3k) const { return std::sqrt(std::pow(10.0, snr3k / 10) * 2 * noiseSigma * noiseSigma * 3000 / rate); }
    // AM with carrier-to-noise (3 kHz) snr3k; the carrier is on between onSec and offSec; modulated from modSec
    void am(double hz, double snr3k, double audioBw, double onSec = 0, double offSec = 1e9, double modSec = 0) {
        Voice v(rate, audioBw); const double a = amp(snr3k), w = 2 * M_PI * (hz + offsetHz - centre) / rate;
        for (size_t i = 0; i < n; i++) {
            const double t = (double)i / rate; const float m = v.next();
            if (t < onSec || t >= offSec) continue;
            const float e = (float)(a * (1.0 + (t >= modSec ? 0.5 * clip1(m * 0.5f) : 0.0)));
            x[i] += cf32((float)std::cos(w * (double)i), (float)std::sin(w * (double)i)) * e;
        }
    }
    void tone(double hz, double snr3k) { const double a = amp(snr3k), w = 2 * M_PI * (hz + offsetHz - centre) / rate; for (size_t i = 0; i < n; i++) x[i] += cf32((float)std::cos(w * (double)i), (float)std::sin(w * (double)i)) * (float)a; }
    void ssb(double hz, double snr3k) { Voice v(rate, 2500); const double a = amp(snr3k) * 0.9, w = 2 * M_PI * (hz + offsetHz + 1500 - centre) / rate; for (size_t i = 0; i < n; i++) { const float m = v.next(); x[i] += cf32((float)std::cos(w * (double)i), (float)std::sin(w * (double)i)) * (float)(a * m); } }
    void data(double hz, double snr3k) { for (double s : {-425.0, 425.0}) tone(hz + s, snr3k - 3); }
    void noise() { for (auto& v : x) v += cf32((float)(gn(rng) * noiseSigma), (float)(gn(rng) * noiseSigma)); }
};

static std::vector<AmFound> run(Span& s, const AmFindConfig& cfg, AmFinder& f) {
    s.noise();
    f.configure(s.rate, s.centre, cfg);
    for (size_t i = 0; i < s.n; i += 20000) f.feed(s.x.data() + i, std::min<size_t>(20000, s.n - i));
    return f.found();
}
static const AmFound* at(const std::vector<AmFound>& r, double hz, double tol = 400) { const AmFound* b = nullptr; for (const auto& x : r) if (std::fabs(x.rawHz - hz) < tol && (!b || x.snrDb > b->snrDb)) b = &x; return b; }
struct Tally { int found = 0, missed = 0, falseAm = 0, wrongKind = 0; };
static void score(const char* name, const std::vector<AmFound>& r, const std::vector<double>& truthAm, const std::vector<double>& truthOther, double tol, Tally& t) {
    Tally l;
    for (double h : truthAm) { auto* f = at(r, h, tol); if (f && f->kind == AmFindKind::Am) l.found++; else { l.missed++; printf("  %s missed %.4f MHz\n", name, h / 1e6); } }
    for (const auto& f : r) {
        if (f.kind != AmFindKind::Am) continue;
        bool ok = false; for (double h : truthAm) if (std::fabs(f.rawHz - h) < tol) ok = true;
        if (!ok) { l.falseAm++; printf("  %s false AM at %.4f MHz snr %.1f\n", name, f.rawHz / 1e6, f.snrDb); }
    }
    for (double h : truthOther) { auto* f = at(r, h, tol); if (f && f->kind == AmFindKind::Am) { l.wrongKind++; printf("  %s non-AM read as AM at %.4f MHz\n", name, h / 1e6); } }
    printf("%-14s found %d missed %d false %d wrongKind %d (rows %zu)\n", name, l.found, l.missed, l.falseAm, l.wrongKind, r.size());
    t.found += l.found; t.missed += l.missed; t.falseAm += l.falseAm; t.wrongKind += l.wrongKind;
}

int main() {
    Tally T;
    // medium wave, 9 kHz raster: strong, medium and weak AM, a birdie, an SSB voice, a data pair
    { Span s(1e6, 1.0e6, 22, -70); s.am(603e3, 50, 3500); s.am(639e3, 38, 2500); s.am(711e3, 28, 4500); s.am(891e3, 40, 3000); s.tone(765e3, 40); s.ssb(1017e3 - 20e3, 40); s.data(543e3, 40);
      AmFinder f; AmFindConfig c; c.rasterHz = 9e3; auto r = run(s, c, f);
      score("MW 9k", r, {603e3, 639e3, 711e3, 891e3}, {765e3, 1017e3 - 20e3 + 1500, 543e3}, 400, T);
      auto* a = at(r, 603e3); CHECK(a && a->onRaster && std::fabs(a->hz - 603e3) < 1, "snap to the 9 kHz raster"); CHECK(a && a->bandwidthHz > 3000, "bandwidth %.0f", a ? a->bandwidthHz : 0);
      auto* b = at(r, 765e3); CHECK(b && b->kind == AmFindKind::Carrier, "birdie is a carrier"); }
    // medium wave, 10 kHz raster with a 600 Hz radio error: the raster fit takes it out
    { Span s(1e6, 1.2e6, 22, -70); s.offsetHz = 600; for (double h : {770e3, 880e3, 1010e3, 1130e3}) s.am(h, 45, 3000);
      AmFinder f; AmFindConfig c; c.rasterHz = 10e3; auto r = run(s, c, f);
      score("MW 10k +600Hz", r, {770e3 + 600, 880e3 + 600, 1010e3 + 600, 1130e3 + 600}, {}, 400, T);
      CHECK(std::fabs(f.rasterOffsetHz() - 600) < 100, "raster offset %.0f", f.rasterOffsetHz());
      auto* a = at(r, 880e3 + 600); CHECK(a && a->onRaster && std::fabs(a->hz - 880e3) < 1, "snapped %.1f", a ? a->hz : 0); }
    // shortwave, 5 kHz raster
    { Span s(2e6, 7.3e6, 22, -70); s.am(7205e3, 45, 4000); s.am(7255e3, 32, 3000); s.am(7330e3, 24, 4500); s.am(7385e3, 40, 2800); s.tone(7420e3, 38); s.ssb(7145e3, 40); s.data(7100e3, 40);
      AmFinder f; AmFindConfig c; c.rasterHz = 5e3; auto r = run(s, c, f);
      score("SW 5k", r, {7205e3, 7255e3, 7330e3, 7385e3}, {7420e3, 7146.5e3, 7100e3}, 400, T); }
    // airband: 25 kHz and 8.33 kHz carriers keying up, one continuous
    { Span s(1e6, 127.5e6, 40, -70); s.am(127.075e6, 42, 2800, 3, 12); s.am(127.0583333e6, 35, 2800, 20, 28); s.am(127.1083333e6, 30, 2600, 8, 34, 8); s.am(127.9e6, 44, 2800, 0, 1e9); s.am(127.2166667e6, 26, 2600, 30, 39); s.tone(127.3e6, 40);
      AmFinder f; AmFindConfig c; c.rasterHz = 8333.3333; c.continuousSec = 30; auto r = run(s, c, f);
      for (const auto& x : r) printf("  air row %.4f kind %s snr %.1f line %.1f act %d seen-first %.1f last %.1f\n", x.rawHz / 1e6, amFindKindName(x.kind), x.snrDb, x.lineDb, (int)x.active, x.firstSec, x.lastSec);
      auto* cont = at(r, 127.9e6); CHECK(cont && cont->continuous && cont->active, "continuous carrier marked");
      auto* k = at(r, 127.075e6); CHECK(k && k->kind == AmFindKind::Am && !k->active, "keyed-up AM seen, now idle");
      auto* b = at(r, 127.1083333e6); CHECK(b && b->onRaster, "8.33 on raster");
      score("air 25/8.33", r, {127.075e6, 127.0583333e6, 127.1083333e6, 127.9e6, 127.2166667e6}, {127.3e6}, 400, T); }
    // unknown raster: no snapping, every AM found at the measured frequency
    { Span s(2e6, 27.0e6, 22, -70); s.am(26.9677e6, 40, 3000); s.am(27.0123e6, 34, 3000); s.am(27.0912e6, 28, 3000); s.tone(27.05e6, 40);
      AmFinder f; auto r = run(s, AmFindConfig{}, f);
      score("unknown", r, {26.9677e6, 27.0123e6, 27.0912e6}, {27.05e6}, 300, T);
      auto* a = at(r, 27.0123e6); CHECK(a && !a->onRaster && std::fabs(a->rawHz - 27.0123e6) < 100, "measured within 100 Hz (%.1f)", a ? a->rawHz - 27.0123e6 : 0); }
    printf("TOTAL found %d missed %d false %d wrongKind %d\n", T.found, T.missed, T.falseAm, T.wrongKind);
    CHECK(T.missed == 0 && T.falseAm == 0 && T.wrongKind == 0, "counts");
    // noise sweep: one AM carrier, the lowest SNR (3 kHz) at which all 3 runs find it as AM
    double thr = 99;
    for (double snr = 40; snr >= -2; snr -= 2) {
        int hit = 0;
        for (int rep = 0; rep < 3; rep++) { Span s(1e6, 1.0e6, 20, -70); s.am(711e3, snr, 3000); AmFinder f; AmFindConfig c; c.rasterHz = 9e3; auto r = run(s, c, f); auto* a = at(r, 711e3); if (a && a->kind == AmFindKind::Am) hit++; }
        printf("snr %5.1f dB: %d/3 found as AM\n", snr, hit);
        if (hit == 3) thr = snr; else break;
    }
    printf("AM found at SNR >= %.0f dB (3 kHz)\n", thr);
    CHECK(thr <= 22, "threshold %.0f", thr);
    // no signal at all: nothing found
    { Span s(1e6, 1.0e6, 15, -70); AmFinder f; auto r = run(s, AmFindConfig{}, f); CHECK(r.empty(), "noise only: %zu rows", r.size()); }
    // auto tune: strongest active, follows a new key-up, hang, lockout, priority
    {
        AmAutoTune t; t.cfg.hangSec = 4; t.cfg.lockoutHz = {120.0e6};
        auto sig = [](double hz, double snr, bool act) { AmFound f; f.hz = f.rawHz = hz; f.snrDb = (float)snr; f.active = act; return f; };
        double hz = 0;
        auto d = t.step(1, {sig(121.5e6, 20, true), sig(124.0e6, 30, true), sig(120.0e6, 50, true)}, hz); CHECK(d == 124.0e6, "strongest active, lockout skipped (%.0f)", d); hz = d;
        d = t.step(2, {sig(121.5e6, 20, true), sig(124.0e6, 30, true), sig(125.0e6, 40, true)}, hz); CHECK(d == 0, "stays while the current is active");
        d = t.step(3, {sig(121.5e6, 20, true), sig(124.0e6, 30, false), sig(125.0e6, 40, true)}, hz); CHECK(d == 0, "hang time");
        d = t.step(8, {sig(121.5e6, 20, true), sig(124.0e6, 30, false), sig(125.0e6, 40, true)}, hz); CHECK(d == 125.0e6, "follows new activity after the hang (%.0f)", d); hz = d;
        t.cfg.priorityHz = {121.5e6};
        d = t.step(9, {sig(121.5e6, 12, true), sig(125.0e6, 40, true)}, hz); CHECK(d == 121.5e6, "priority preempts (%.0f)", d);
    }
    printf(fails ? "FAILED %d\n" : "ok\n", fails);
    return fails ? 1 : 0;
}
