// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// SSTV by hand: Start (a picture begins now, no VIS or sync wait), the slant / shift re-render of a finished picture from its stored
// audio, and the mode re-decode.
#include "dect2/hfdig/hfdig_gen.h"
#include "dect2/hfdig/hfdig_sstv.h"
#include "dect2/hfdig/hfdig_tel.h"
#include <cmath>
#include <cstdio>
#include <vector>
using namespace dect2;
#include "../common/test_util.h"

static void feed(HfdigSstv& d, const SynthConfig& cfg, double sec) {
    auto gen = makeSstvTestAudio(cfg);
    std::vector<float> buf(800);
    for (int i = 0; i < (int)(sec * 10); i++) { gen->generate(buf.data(), buf.size()); d.feedAudio(buf.data(), buf.size()); }
}
static double mae(const HfdigSstvImage& im, int x0, int x1, int y0, int y1, const HfdigSstvImage& ref, int dx) {
    double s = 0; int n = 0;
    for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) for (int c = 0; c < 3; c++) {
        s += std::abs((int)im.rgb[((size_t)y * im.width + x) * 3 + c] - (int)ref.rgb[((size_t)y * ref.width + x + dx) * 3 + c]); n++;
    }
    return s / n;
}

int main() {
    SynthConfig cfg;
    cfg.modeOpt[1] = 0; cfg.modeOpt[2] = 1;   // Robot 36, no VIS header
    // 1. Start by hand before any audio: the picture is decoded and matches the test picture
    {
        auto d = makeSstvDecoder();
        d->manualStart(0);
        feed(*d, cfg, 45);
        HfdigSstvTelemetry t; d->telemetry(t);
        CHECK(t.picturesDone >= 1 && t.image, "manual start: no picture (%llu)", (unsigned long long)t.picturesDone);
        if (t.image) {
            std::vector<uint8_t> ref; sstvTestPicture(t.image->width, t.image->height, ref);
            double s = 0; for (size_t i = 0; i < ref.size() && i < t.image->rgb.size(); i++) s += std::abs((int)ref[i] - (int)t.image->rgb[i]);
            CHECK(s / ref.size() < 12, "manual start: picture error %.1f", s / ref.size());
            {   // diagnostics: per-channel error on even and odd rows, and the error against the reference rows shifted by dy
                const int W = (int)t.image->width, H = (int)t.image->height;
                const int RH = (int)(ref.size() / (3 * (size_t)W));
                double ce[3] = {0, 0, 0}, co[3] = {0, 0, 0};
                int ne = 0, no = 0;
                for (int y = 0; y < H && y < RH; y++) {
                    for (int x = 0; x < W; x++) for (int c = 0; c < 3; c++) {
                        const size_t i = ((size_t)y * W + x) * 3 + c;
                        const double d = std::abs((int)ref[i] - (int)t.image->rgb[i]);
                        if (y & 1) co[c] += d; else ce[c] += d;
                    }
                    if (y & 1) no += W; else ne += W;
                }
                printf("sstv diag even rows R %.1f G %.1f B %.1f | odd rows R %.1f G %.1f B %.1f\n",
                       ce[0] / ne, ce[1] / ne, ce[2] / ne, co[0] / no, co[1] / no, co[2] / no);
                for (int dy = -2; dy <= 2; dy++) {
                    double s2 = 0; int n2 = 0;
                    for (int y = 3; y < H - 3 && y + dy < RH; y++) for (int x = 0; x < W; x++) for (int c = 0; c < 3; c++) {
                        s2 += std::abs((int)ref[((size_t)(y + dy) * W + x) * 3 + c] - (int)t.image->rgb[((size_t)y * W + x) * 3 + c]);
                        n2++;
                    }
                    printf("sstv diag row offset %d: %.1f\n", dy, s2 / n2);
                }
                {   // channel means, channel-swap and inversion errors, best horizontal shift
                    double mr[3] = {0, 0, 0}, mq[3] = {0, 0, 0}, sw = 0, inv = 0;
                    int nn = 0;
                    const size_t n = std::min(ref.size(), t.image->rgb.size());
                    for (size_t p = 0; p + 2 < n; p += 3) for (int c = 0; c < 3; c++) {
                        mr[c] += ref[p + c]; mq[c] += t.image->rgb[p + c];
                        sw += std::abs((int)ref[p + 2 - c] - (int)t.image->rgb[p + c]);
                        inv += std::abs(255 - (int)t.image->rgb[p + c] - (int)ref[p + c]);
                        nn++;
                    }
                    const double npx = (double)(n / 3);
                    printf("sstv diag mean ref R %.1f G %.1f B %.1f | decoded R %.1f G %.1f B %.1f\n",
                           mr[0] / npx, mr[1] / npx, mr[2] / npx, mq[0] / npx, mq[1] / npx, mq[2] / npx);
                    printf("sstv diag swapped R/B error %.1f, inverted error %.1f\n", sw / nn, inv / nn);
                    int bestDx = 0; double bestE = 1e9;
                    for (int dx = -40; dx <= 40; dx += 2) {
                        double s3 = 0; int n3 = 0;
                        for (int y = 3; y < H - 3 && y < RH; y++) for (int x = 40; x < W - 40; x++) for (int c = 0; c < 3; c++) {
                            s3 += std::abs((int)ref[((size_t)y * W + x + dx) * 3 + c] - (int)t.image->rgb[((size_t)y * W + x) * 3 + c]);
                            n3++;
                        }
                        if (s3 / n3 < bestE) { bestE = s3 / n3; bestDx = dx; }
                    }
                    printf("sstv diag best horizontal shift %d error %.1f\n", bestDx, bestE);
                }
            }
        }
        // 2. slant and shift: a +12 px shift moves the content right by 12 px; a slant moves lower rows more
        if (t.image) {
            const HfdigSstvImage base = *t.image;
            CHECK(t.adjustable, "a finished picture is adjustable");
            d->redecode(-1, 0, 12);
            d->telemetry(t);
            CHECK(t.image && t.image->supersedes == base.id && t.image->id != base.id, "re-render gives a new picture that replaces the old");
            if (t.image) {
                const double shifted = mae(*t.image, 40, 280, 10, 50, base, -12), plain = mae(*t.image, 40, 280, 10, 50, base, 0);
                CHECK(shifted < plain, "shift +12: content moved right (%.1f vs %.1f)", shifted, plain);
                const HfdigSstvImage s1 = *t.image;
                d->redecode(-1, 3000, 0);
                d->telemetry(t);
                CHECK(t.image && std::fabs(t.image->slantPpm - base.slantPpm - 3000) < 1, "slant adjustment is reported");
                if (t.image) {
                    const double top = mae(*t.image, 40, 280, 4, 24, base, 0), bottom = mae(*t.image, 40, 280, 216, 236, base, 0);
                    CHECK(bottom > top, "slant moves lower lines more (%.1f vs %.1f)", bottom, top);
                }
            }
            // 3. mode re-decode: the same audio read as Robot 72 is a Robot 72 picture
            d->redecode(1, 0, 0);
            d->telemetry(t);
            CHECK(t.image && t.image->mode == "Robot 72" && t.modeIndex == 1, "mode re-decode: %s", t.image ? t.image->mode.c_str() : "none");
            d->redecode(-1, 0, 0);
            d->telemetry(t);
            CHECK(t.image && t.image->mode == "Robot 36", "Auto goes back to the first detected mode");
        }
    }
    // 4. Stop by hand keeps the part received
    {
        auto d = makeSstvDecoder();
        d->manualStart(0);
        feed(*d, cfg, 20);
        d->manualStop();
        HfdigSstvTelemetry t; d->telemetry(t);
        CHECK(t.state == 2 && t.image && t.image->lines > 4 && !t.image->complete, "stop keeps a partial picture (state %d)", t.state);
    }
    return testSummary("hfdig_sstv_manual");
}
