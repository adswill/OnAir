// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors
// MUSE end to end: picture (colour bars + zone plate) -> generator -> FM RF -> demod -> sync -> picture; PSNR, lock time, noise, clock error, wobble.
#include "dect2/muse/muse_demod.h"
#include "dect2/muse/muse_gen.h"
#include "dect2/muse/muse_picture.h"
#include "dect2/muse/muse_sync.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <random>
using namespace dect2::muse;

static const double kPi = 3.14159265358979323846;

static MusePicture makePicture() {
    MusePicture p; p.w = 1122; p.h = 1032; p.rgba.resize((size_t)p.w * p.h * 4);
    const float bars[8][3] = {{.9f, .9f, .9f}, {.9f, .9f, .1f}, {.1f, .9f, .9f}, {.1f, .9f, .1f}, {.9f, .1f, .9f}, {.9f, .1f, .1f}, {.1f, .1f, .9f}, {.1f, .1f, .1f}};
    for (int y = 0; y < p.h; y++)
        for (int x = 0; x < p.w; x++) {
            float c[3];
            if (y < 560) {
                const double pos = x / 140.25; const int i = std::min(7, (int)pos); const double fr = pos - i;
                const double m = fr > 0.85 && i < 7 ? 0.5 - 0.5 * std::cos(kPi * (fr - 0.85) / 0.15) : 0.0;   // 21 px soft edge
                for (int k = 0; k < 3; k++) c[k] = (float)(bars[i][k] * (1 - m) + bars[std::min(7, i + 1)][k] * m);
            } else {
                const double dx = x - p.w / 2.0, dy = y - 796.0;
                const float v = (float)(0.5 + 0.4 * std::cos(kPi * 1.1e-4 * (dx * dx + dy * dy)));
                c[0] = c[1] = c[2] = v;
            }
            for (int k = 0; k < 3; k++) p.rgba[((size_t)y * p.w + x) * 4 + k] = (uint8_t)std::lround(std::clamp(c[k], 0.f, 1.f) * 255);
            p.rgba[((size_t)y * p.w + x) * 4 + 3] = 255;
        }
    return p;
}

struct Psnr { double luma, rgb; };
// luma PSNR over rows [y0,y1) with the decoded picture shifted by (dx,dy) against the reference
static double psnrRegion(const MusePicture& ref, const MuseRgba& got, int y0, int y1, int dx = 0, int dy = 0) {
    double e = 0; size_t n = 0;
    for (int y = y0; y < y1; y++)
        for (int x = 24; x < 1098; x++) {
            const uint8_t* a = &ref.rgba[((size_t)y * 1122 + x) * 4]; const uint8_t* b = &got.rgba[((size_t)(y + dy) * 1122 + x + dx) * 4];
            const double d = (0.212 * a[0] + 0.701 * a[1] + 0.087 * a[2]) - (0.212 * b[0] + 0.701 * b[1] + 0.087 * b[2]); e += d * d; n++;
        }
    return 10 * std::log10(255.0 * 255.0 / std::max(e / n, 1e-6));
}
static Psnr psnr(const MusePicture& ref, const MuseRgba& got) {
    double ey = 0, er = 0; size_t n = 0;
    for (int y = 24; y < 1008; y++)
        for (int x = 24; x < 1098; x++) {
            const uint8_t* a = &ref.rgba[((size_t)y * 1122 + x) * 4]; const uint8_t* b = &got.rgba[((size_t)y * 1122 + x) * 4];
            const double ya = 0.212 * a[0] + 0.701 * a[1] + 0.087 * a[2], yb = 0.212 * b[0] + 0.701 * b[1] + 0.087 * b[2];
            ey += (ya - yb) * (ya - yb);
            for (int k = 0; k < 3; k++) er += (double)(a[k] - b[k]) * (a[k] - b[k]) / 3.0;
            n++;
        }
    return {10 * std::log10(255.0 * 255.0 / std::max(ey / n, 1e-6)), 10 * std::log10(255.0 * 255.0 / std::max(er / n, 1e-6))};
}

struct Result { bool locked = false; int frames = 0; double lockMs = -1, firstFrameMs = -1; Psnr p{0, 0}; std::vector<float> levels; std::array<Control, 2> ctrl; bool ctrlOk = false, levelsOk = false, pulseOk = false; double ppm = 0; unsigned missed = 0, reanchors = 0; };

static Result run(const std::vector<float>& rf, const MusePicture& pic) {
    Result r;
    MuseDemod d(MuseDemod::Input::Rf, 62.5e6);
    std::vector<float> w;
    d.process(rf.data(), rf.size(), w);
    MuseSync s(d.outRate());
    std::vector<MuseSyncFrame> all;
    for (size_t p = 0; p < w.size(); p += 65537) {
        s.process(w.data() + p, std::min<size_t>(65537, w.size() - p));
        for (auto& f : s.take()) all.push_back(std::move(f));
    }
    const MuseSyncStats st = s.stats();
    r.locked = st.lockSample >= 0; r.frames = (int)all.size(); r.missed = (unsigned)st.missed; r.reanchors = (unsigned)st.reanchors;
    for (auto& a : st.anchorLog) std::printf("  anchor mismatch at line %llu (row count said %d)\n", (unsigned long long)a.first, a.second);
    r.ppm = (st.periodRatio - 1.0) * 1e6;
    if (r.locked) r.lockMs = st.lockSample / d.outRate() * 1e3;
    if (!all.empty()) {
        const MuseSyncFrame& f = all.back();
        r.firstFrameMs = all.front().endSample / d.outRate() * 1e3;
        r.levels = f.levels; r.ctrl = f.ctrl;
        r.levelsOk = f.levelsOk; r.pulseOk = f.pulseOk;
        r.ctrlOk = f.ctrl[0].motionInfo == 1 && f.ctrl[1].motionInfo == 1 && f.ctrl[0].hMotion == 5 && f.ctrl[1].still == 1;
        r.p = psnr(pic, musePicture(f.levels, f.ctrl));
    }
    return r;
}
static void print(const char* tag, const Result& r) {
    std::printf("%s: lock %s at %.3f ms (first frame done %.1f ms), frames %d, PSNR luma %.1f dB rgb %.1f dB, ctrl %d levels %d pulses %d, line period %+.1f ppm, missed %u reanchors %u\n",
                tag, r.locked ? "yes" : "NO", r.lockMs, r.firstFrameMs, r.frames, r.p.luma, r.p.rgb, r.ctrlOk, r.levelsOk, r.pulseOk, r.ppm, r.missed, r.reanchors);
}
static std::vector<float> repeat(const std::vector<float>& a, int n) { std::vector<float> o; for (int i = 0; i < n; i++) o.insert(o.end(), a.begin(), a.end()); return o; }

// FM from an already band-limited waveform (for the wobble case).
static std::vector<float> fmFromWave(const std::vector<float>& w, double fs) {
    std::vector<float> o(w.size()); double ph = 0;
    for (size_t i = 0; i < w.size(); i++) { o[i] = (float)std::cos(ph); ph += 2 * kPi * (12.5e6 + 1.9e6 * (w[i] - 128.0) / 112.0) / fs; if (ph > 2 * kPi) ph -= 2 * kPi; }
    return o;
}

int main() {
    int fails = 0;
    const MusePicture pic = makePicture();
    Control c; c.motionInfo = 1; c.still = 1; c.hMotion = 5;
    const MuseFrameOut fr = museGenerateFrame(pic, c);

    // 0. picture stage alone (generator baseband straight into the decoder): where is the loss?
    {
        std::array<Control, 2> cc; cc[0] = c; cc[0].fieldPhaseY = 0; cc[1] = c; cc[1].fieldPhaseY = 1;
        const MuseRgba d = musePicture(fr.baseband, cc);
        std::printf("direct decode: luma PSNR bars %.1f dB, plate %.1f dB, whole %.1f dB\n", psnrRegion(pic, d, 24, 540), psnrRegion(pic, d, 580, 1008), psnrRegion(pic, d, 24, 1008));
        for (int dy = -1; dy <= 1; dy++) { std::printf("  shift dy %+d:", dy); for (int dx = -2; dx <= 2; dx++) std::printf(" %.1f", psnrRegion(pic, d, 580, 1008, dx, dy)); std::printf("\n"); }
        for (int dy = -1; dy <= 1; dy++) { std::printf("  bars shift dy %+d:", dy); for (int dx = -2; dx <= 2; dx++) std::printf(" %.1f", psnrRegion(pic, d, 30, 530, dx, dy)); std::printf("\n"); }
        std::vector<float> rx(fr.baseband.size()); museEmulateRx(fr.baseband.data(), rx.data());
        double e = 0; size_t n = 0;
        for (int f = 0; f < 2; f++) for (int r = 0; r < kFieldRows; r++) for (int k = 0; k < kLumaW; k++) { const size_t i = (size_t)(kLumaRow0[f] + r) * kW + kLumaCol0 + k; const double q = rx[i] - fr.target[i]; e += q * q; n++; }
        std::printf("  receiver stages vs target in the luma area: rms %.3f levels\n", std::sqrt(e / n));
    }

    // 1. clean chain
    const std::vector<float> rf4 = museFmRf(repeat(fr.baseband, 4));
    const Result a = run(rf4, pic);
    print("clean", a);
    if (!a.levels.empty()) {
        double e = 0; size_t n = 0;
        for (int f = 0; f < 2; f++) for (int r = 0; r < kFieldRows; r++) for (int k = 0; k < kLumaW; k++) { const size_t i = (size_t)(kLumaRow0[f] + r) * kW + kLumaCol0 + k; const double q = a.levels[i] - fr.baseband[i]; e += q * q; n++; }
        std::printf("  sync levels vs generator baseband (luma area): rms %.3f levels; field phases %d %d, chroma phases %d %d\n", std::sqrt(e / n),
                    a.ctrl[0].fieldPhaseY.value_or(-1), a.ctrl[1].fieldPhaseY.value_or(-1), a.ctrl[0].framePhaseC.value_or(-1), a.ctrl[1].framePhaseC.value_or(-1));
    }
    if (!a.locked || a.frames < 2) { fails++; std::printf("FAIL: no lock / frames\n"); }
    if (a.p.luma < 28.0) { fails++; std::printf("FAIL: luma PSNR %.1f < 28\n", a.p.luma); }
    if (!a.ctrlOk || !a.levelsOk || !a.pulseOk) { fails++; std::printf("FAIL: control / levels / frame pulses\n"); }
    if (a.lockMs > 5.0) { fails++; std::printf("FAIL: lock slower than 5 ms\n"); }

    // 2. FM noise sweep
    std::mt19937 rng(1); std::normal_distribution<float> nd(0.f, 1.f);
    const std::vector<float> rf3 = museFmRf(repeat(fr.baseband, 3));
    for (int cnr = 40; cnr >= 20; cnr -= 5) {
        const float sig = (float)std::sqrt(0.5 * 31.25e6 / (20e6 * std::pow(10.0, cnr / 10.0)));
        std::vector<float> nz(rf3); for (auto& v : nz) v += sig * nd(rng);
        char tag[32]; std::snprintf(tag, sizeof tag, "CNR %d dB", cnr);
        const Result x = run(nz, pic);
        print(tag, x);
        if (cnr >= 30 && (!x.locked || x.frames < 1 || x.p.luma < 20.0)) { fails++; std::printf("FAIL: sync under noise at %d dB\n", cnr); }
    }

    // 3. sample clock +-50 ppm
    for (double ppm : {-50.0, 50.0}) {
        const Result x = run(museFmRf(repeat(fr.baseband, 3), 62.5e6 * (1 + ppm * 1e-6)), pic);
        char tag[32]; std::snprintf(tag, sizeof tag, "clock %+.0f ppm", ppm);
        print(tag, x);
        if (!x.locked || x.frames < 1 || x.p.luma < 26.0) { fails++; std::printf("FAIL: sync at %+.0f ppm\n", ppm); }
    }

    // 4. time-base wobble: 100 ns at 100 Hz plus 20 ns at the line rate
    {
        const std::vector<float> wave = museInterpolate(repeat(fr.baseband, 3), 62.5e6);
        std::vector<float> wob(wave.size());
        for (size_t i = 0; i < wave.size(); i++) {
            const double t = i / 62.5e6, q = i + 6.25 * std::sin(2 * kPi * 100 * t) + 1.25 * std::sin(2 * kPi * 15734 * t);
            const long k = std::clamp((long)std::floor(q), 1L, (long)wave.size() - 3); const float u = (float)(q - k);
            const float p0 = wave[k - 1], p1 = wave[k], p2 = wave[k + 1], p3 = wave[k + 2];
            wob[i] = p1 + 0.5f * u * (p2 - p0 + u * (2 * p0 - 5 * p1 + 4 * p2 - p3 + u * (3 * (p1 - p2) + p3 - p0)));
        }
        const Result x = run(fmFromWave(wob, 62.5e6), pic);
        print("wobble", x);
        if (!x.locked || x.frames < 1 || x.p.luma < 24.0) { fails++; std::printf("FAIL: sync with wobble\n"); }
    }
    std::printf(fails ? "muse_pic: FAILED\n" : "muse_pic: ok\n");
    return fails ? 1 : 0;
}
