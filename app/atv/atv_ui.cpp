// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Analog TV screens: the picture with a line scope, the status lamps, the vertical-interval and level panels, the receiver readouts and the options
// of the test signal. The receiver (AtvReceiver) makes the pictures; the telemetry carries the waveforms and the numbers.
#include "app.h"
#include "dect2/atv/atv_aspect.h"
#include "dect2/atv/atv_enhance.h"
#include "dect2/atv/atv_ghost.h"
#include "panels/enhance_ui.h"
#include "ui/video_adjust.h"
#include "dect2/atv/atv_std.h"
#include "dect2/atv/atv_synth_follow.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <future>
#include <memory>
#include <vector>

namespace {

struct VEnhResult { std::vector<uint8_t> rgba; int w = 0, h = 0; std::shared_ptr<const AtvFrame> src; };

struct State {
    bool loaded = false, wasRunning = false;
    gfx::Image* img = nullptr;                  // the picture as a texture
    vadj::Control adjust;                       // display brightness and contrast (#239)
    enhui::LiveTex enh;                         // the Enhance control on the frame grab (worked on the newest frame when the last is done)
    int imgW = 0, imgH = 0;
    uint64_t frameSeq = 0;
    std::shared_ptr<const AtvFrame> frame;      // the last picture (for the caption)
    int deint = 0;                              // 0 weave, 1 bob
    int letterbox = 0;                          // 0 automatic (16:9 fills the window, 4:3 keeps bars), 1 on, 2 off (atvPictureRect)
    int aspect[4] = {0, 0, 0, 0};               // picture format per modulation (AM, FM video, NBTV on AM, NBTV on FM): 0 Auto, 1 4:3, 2 16:9 (atv_aspect.h)
    int sysHint = -1, colHint = -1;             // -1 automatic
    bool colourOn = true;
    bool comb3d = false, pushedComb3d = false;
    float saturation = 1.f, hue = 0.f;
    int detector = 0;                           // 0 automatic, 1 envelope only
    bool snow = false;                          // show the noise of an empty channel instead of nothing (kept in the settings)
    int soundSys = 0;                           // 0 automatic (NICAM, A2), 1 FM / AM sound carrier only
    int dualCh = 0;                             // two-language sound: 0 first, 1 second
    bool sndGate = false;                       // FM sound noise gate (off: it can mute speech at weak signals)
    int pushedSndGate = -1;
    bool sndPll = false;                        // FM sound: phase-locked loop demodulator (off: the discriminator)
    int pushedSndPll = -1;
    int denoise = -1;                           // temporal noise reduction: -1 automatic (slows the drawing of a still picture), 0 off, 1 light, 2 medium, 3 strong
    int pushedDenoise = -9;
    int pushedSnow = -1, pushedSoundSys = -1, pushedDualCh = -1;
    int pushedDeint = -1, pushedSys = -2, pushedCol = -2, pushedDet = -1, pushedMod = -1, pushedLines = -1;
    float pushedFps = -1.f;
    bool pushedColourOn = true;
    float pushedSat = -1.f, pushedHue = -999.f;
    float pushedVol = -1.f;
    bool pushedMute = false;
    // the video enhancer (atv_enhance.h): runs on a worker so the picture thread never waits for it
    int vLevel = 1;                             // 0 off, 1 light, 2 full
    int vSize = 0;                              // 0 as received, 1 720p, 2 1080p
    float vTemporal = 1.f, vSpatial = 1.f, vChroma = 1.f, vSharpen = 1.f;   // Advanced
    bool vAdvanced = false, vSquare = false, vReset = false;
    bool vDeint = false;                        // Advanced: adaptive deinterlace of the enhancer (atv_deint.h)
    bool vMc = true;                            // Advanced: motion-compensated denoise on weak signals (atv_enhance_mc.h)
    float vNoiseSharp = 1.f;                    // Advanced: noise-aware sharpening (atv_sharpen.h), fades out with the noise
    dect2::AtvEnhancer venh;                   // used by the worker only while vJob is running
    std::future<VEnhResult> vJob;
    std::atomic<double> vMs{0};                             // the last picture's time on the worker
    int lastSys = 0;
};
State S;

// engine standard 9 is analog TV
bool live(const App& a) { return a.rx.standard == 9; }

void loadState() {
    if (S.loaded) return;
    S.loaded = true;
    S.deint = (int)plat::prefs().getI("atvDeint", 0) == 1 ? 1 : 0;
    S.snow = plat::prefs().getI("atvSnow", 0) != 0;
    S.vLevel = (int)std::clamp(plat::prefs().getI("atvVEnh", 1), 0L, 2L);
    S.vSize = (int)std::clamp(plat::prefs().getI("atvVEnhSize", 0), 0L, 2L);
    S.vTemporal = (float)std::clamp(plat::prefs().getI("atvVEnhT", 100), 0L, 200L) / 100.f;
    S.vSpatial = (float)std::clamp(plat::prefs().getI("atvVEnhS", 100), 0L, 200L) / 100.f;
    S.vChroma = (float)std::clamp(plat::prefs().getI("atvVEnhC", 100), 0L, 200L) / 100.f;
    S.vSharpen = (float)std::clamp(plat::prefs().getI("atvVEnhH", 100), 0L, 200L) / 100.f;
    S.vDeint = plat::prefs().getI("atvVEnhD", 0) != 0;
    S.vMc = plat::prefs().getI("atvVEnhM", 1) != 0;
    S.vNoiseSharp = (float)std::clamp(plat::prefs().getI("atvVEnhN", 100), 0L, 200L) / 100.f;
    S.denoise = (int)std::clamp(plat::prefs().getI("atvDenoise", -1), -1L, 3L);
    S.letterbox = (int)std::clamp(plat::prefs().getI("atvLetterbox", 0), 0L, 2L);
    S.aspect[0] = (int)std::clamp(plat::prefs().getI("atvAspect0", 0), 0L, 2L);
    S.aspect[1] = (int)std::clamp(plat::prefs().getI("atvAspect1", 0), 0L, 2L);
    S.aspect[2] = (int)std::clamp(plat::prefs().getI("atvAspect2", 0), 0L, 2L);
    S.aspect[3] = (int)std::clamp(plat::prefs().getI("atvAspect3", 0), 0L, 2L);
    S.dualCh = (int)plat::prefs().getI("atvDualCh", 0) == 1 ? 1 : 0;
    S.sndGate = plat::prefs().getI("atvSndGate", 0) != 0;
    S.sndPll = plat::prefs().getI("atvSndPll", 0) != 0;
}

const ImVec4 kDim(0.62f, 0.65f, 0.68f, 1);

// name and colour system hints, in the order of AtvSys and AtvColourKind
const char* const kSysNames[] = {"B (7 MHz)", "G (8 MHz)", "I", "D/K", "M", "N", "A (405 lines)", "C", "E (819 lines)", "H", "K'", "L", "L' (band I)"};
static_assert(sizeof(kSysNames) / sizeof(kSysNames[0]) == kAtvSysCount, "a name for every system");
const char* const kColNames[] = {"mono", "PAL", "NTSC", "SECAM"};

void pushControls(App& a) {
    AtvReceiver& rx = a.engine.atv();
    if (S.pushedDeint != S.deint) { rx.setDeinterlace(S.deint); S.pushedDeint = S.deint; }
    if (S.pushedSys != S.sysHint || S.pushedCol != S.colHint) { rx.setStandard(S.sysHint, S.colHint); S.pushedSys = S.sysHint; S.pushedCol = S.colHint; }
    if (S.pushedColourOn != S.colourOn) { rx.setColour(S.colourOn); S.pushedColourOn = S.colourOn; }
    if (S.pushedComb3d != S.comb3d) { rx.setComb3d(S.comb3d); S.pushedComb3d = S.comb3d; }
    if (S.pushedSat != S.saturation) { rx.setSaturation(S.saturation); S.pushedSat = S.saturation; }
    if (S.pushedHue != S.hue) { rx.setHue(S.hue); S.pushedHue = S.hue; }
    if (S.pushedDet != S.detector) { rx.setDetector(S.detector); S.pushedDet = S.detector; }
    if (S.pushedDenoise != S.denoise) { rx.setNoiseReduction(S.denoise); S.pushedDenoise = S.denoise; }
    if (S.pushedSnow != (int)S.snow) { rx.setShowSnow(S.snow); S.pushedSnow = (int)S.snow; }
    if (S.pushedSoundSys != S.soundSys) { rx.setSoundSystem(S.soundSys); S.pushedSoundSys = S.soundSys; }
    if (S.pushedSndGate != (int)S.sndGate) { rx.setSoundGate(S.sndGate); S.pushedSndGate = (int)S.sndGate; }
    if (S.pushedSndPll != (int)S.sndPll) { rx.setSoundPll(S.sndPll); S.pushedSndPll = (int)S.sndPll; }
    if (S.pushedDualCh != S.dualCh) { rx.setDualSound(S.dualCh); S.pushedDualCh = S.dualCh; }
    if (S.pushedLines != a.atvNbtvLines || S.pushedFps != a.atvNbtvFps) { rx.setNbtv(a.atvNbtvLines, a.atvNbtvFps); S.pushedLines = a.atvNbtvLines; S.pushedFps = a.atvNbtvFps; }
    const int mod = a.atvNbtv ? 1 + a.atvNbtv : a.atvFm ? 1 : 0;
    if (S.pushedMod != mod) { rx.setModulation(mod); S.pushedMod = mod; }
}

// the sound controls are shared with the other modes: push them to the receiver when they change or it starts
void tick(App& a) {
    loadState();
    const bool run = a.engine.running();
    if (run) {
        if (!S.wasRunning) {   // a new run: send everything again
            S.pushedDeint = -1; S.pushedSys = -2; S.pushedCol = -2; S.pushedDet = -1; S.pushedMod = -1; S.pushedSat = -1.f; S.pushedHue = -999.f; S.pushedVol = -1.f;
            S.pushedLines = -1; S.pushedFps = -1.f; S.pushedSnow = S.pushedSoundSys = S.pushedDualCh = S.pushedSndGate = S.pushedSndPll = -1; S.pushedDenoise = -9;
            S.pushedColourOn = !S.colourOn;
            S.pushedComb3d = !S.comb3d;
        }
        pushControls(a);
        if (a.volume != S.pushedVol || a.muted != S.pushedMute) {
            a.engine.atv().setVolume(a.volume);
            a.engine.atv().setMuted(a.muted);
            S.pushedVol = a.volume; S.pushedMute = a.muted;
        }
    }
    S.wasRunning = run;
}

// ---------------------------------------------------------------- drawing helpers

std::string num(bool has, const char* fmt, double v) { if (!has) return "-"; char b[40]; snprintf(b, sizeof b, fmt, v); return b; }

void kv(const App& a, const char* k, const std::string& v, float col = 130) {
    ImGui::TextDisabled("%s", k); kvColumn(col * gUi);   // a narrow pane: the column moves left and the value wraps
    ImGui::PushFont(a.mono, 0); ImGui::PushTextWrapPos(0); ImGui::TextUnformatted(v.c_str()); ImGui::PopTextWrapPos(); ImGui::PopFont();
}

struct Grid { float v; const char* label; };

// A trace on a dark plate with level lines. xTicks: labels along the bottom at the given fractions of the width.
void scope(const char* id, ImVec2 size, const std::vector<float>& w, float lo, float hi, std::initializer_list<Grid> hLines,
           std::initializer_list<Grid> xTicks, ImU32 col) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton(id, size);
    const ImVec2 p1(p0.x + size.x, p0.y + size.y);
    dl->AddRectFilled(p0, p1, IM_COL32(8, 9, 10, 255));
    float labW = 34 * gUi;   // room for the widest level label
    for (const Grid& g : hLines) labW = std::max(labW, ImGui::CalcTextSize(g.label).x + 6 * gUi);
    const float labH = ImGui::GetTextLineHeight() + 2;
    const ImVec2 a0(p0.x + labW, p0.y + 4 * gUi), a1(p1.x - 6 * gUi, p1.y - labH);   // the area of the trace
    if (a1.x - a0.x < 20 || a1.y - a0.y < 20) return;
    auto Y = [&](float v) { return a1.y - (v - lo) / (hi - lo) * (a1.y - a0.y); };
    const ImU32 grid = IM_COL32(48, 52, 54, 255), txt = IM_COL32(120, 124, 128, 255);
    float lastY = -FLT_MAX;   // a small scope: a label that would touch the one before it is left out (the grid line stays)
    for (const Grid& g : hLines) {
        const float y = Y(g.v);
        dl->AddLine(ImVec2(a0.x, y), ImVec2(a1.x, y), grid);
        if (std::fabs(y - lastY) < ImGui::GetTextLineHeight()) continue;
        dl->AddText(ImVec2(p0.x + 3 * gUi, y - ImGui::GetTextLineHeight() * 0.5f), txt, g.label);
        lastY = y;
    }
    float lastX = -FLT_MAX;
    for (const Grid& g : xTicks) {
        const float x = a0.x + g.v * (a1.x - a0.x);
        dl->AddLine(ImVec2(x, a0.y), ImVec2(x, a1.y), grid);
        const float tw = ImGui::CalcTextSize(g.label).x, lx = std::min(x - tw * 0.5f, a1.x - tw);
        if (lx < lastX + 4 * gUi) continue;
        dl->AddText(ImVec2(lx, a1.y + 1), txt, g.label);
        lastX = lx + tw;
    }
    if (w.size() < 2) return;
    dl->PushClipRect(a0, a1, true);
    std::vector<ImVec2> pts(w.size());
    for (size_t i = 0; i < w.size(); i++) pts[i] = ImVec2(a0.x + (float)i / (float)(w.size() - 1) * (a1.x - a0.x), Y(std::max(lo, std::min(hi, w[i]))));
    dl->AddPolyline(pts.data(), (int)pts.size(), col, 0, 1.4f);
    dl->PopClipRect();
}

const ImU32 kTrace = IM_COL32(140, 230, 160, 255);

void lineScope(const App& a, ImVec2 size, bool on) {
    const AtvTelemetry& t = a.rx.atv;
    const double us = on && t.lineHz > 1000 ? 1e6 / t.lineHz : 64.0;
    char b1[16], b2[16], b3[16], b4[16];
    snprintf(b1, sizeof b1, "%.0f us", us * 0.25); snprintf(b2, sizeof b2, "%.0f us", us * 0.5); snprintf(b3, sizeof b3, "%.0f us", us * 0.75); snprintf(b4, sizeof b4, "%.0f us", us);
    static const std::vector<float> none;
    scope("##line", size, on ? t.lineWave : none, -0.55f, 1.2f, {{1.f, "white"}, {0.f, "black"}, {-0.43f, "sync"}}, {{0.25f, b1}, {0.5f, b2}, {0.75f, b3}, {1.f, b4}}, kTrace);
}

void vbiScope(const App& a, ImVec2 size, bool on) {
    static const std::vector<float> none;
    scope("##vbi", size, on ? a.rx.atv.vbiWave : none, -0.55f, 1.2f, {{1.f, "white"}, {0.f, "black"}, {-0.43f, "sync"}},
          {{0.f, "0"}, {1.f / 3, "5 lines"}, {2.f / 3, "10 lines"}, {1.f, "15"}}, kTrace);
}

// the spectrum around the vision carrier, dB relative to the strongest part
void spectrumScope(const App& a, ImVec2 size, bool on) {
    const AtvTelemetry& t = a.rx.atv;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##aspec", size);
    const ImVec2 p1(p0.x + size.x, p0.y + size.y);
    dl->AddRectFilled(p0, p1, IM_COL32(8, 9, 10, 255));
    const float labW = 34 * gUi, labH = ImGui::GetTextLineHeight() + 2;
    const ImVec2 a0(p0.x + labW, p0.y + 4 * gUi), a1(p1.x - 6 * gUi, p1.y - labH);
    if (a1.x - a0.x < 20 || a1.y - a0.y < 20) return;
    const float f0 = t.specLoMhz, f1 = t.specHiMhz;
    const ImU32 grid = IM_COL32(48, 52, 54, 255), txt = IM_COL32(120, 124, 128, 255);
    float top = -10, bot = -80;
    if (on && !t.specDb.empty()) { float mx = -200; for (float v : t.specDb) mx = std::max(mx, v); top = std::ceil(mx / 10.f) * 10.f; bot = top - 70.f; }
    auto X = [&](double mhz) { return a0.x + (float)((mhz - f0) / (f1 - f0)) * (a1.x - a0.x); };
    auto Y = [&](float v) { return a1.y - (v - bot) / (top - bot) * (a1.y - a0.y); };
    float lastY = FLT_MAX, lastX = -FLT_MAX;   // a small plot: labels that would touch the one before are left out (the grid lines stay)
    for (float d = bot; d <= top + 0.1f; d += 10.f) {
        dl->AddLine(ImVec2(a0.x, Y(d)), ImVec2(a1.x, Y(d)), grid);
        if (lastY - Y(d) < ImGui::GetTextLineHeight()) continue;
        char b[16]; snprintf(b, sizeof b, "%.0f", d);
        dl->AddText(ImVec2(p0.x + 3 * gUi, Y(d) - ImGui::GetTextLineHeight() * 0.5f), txt, b);
        lastY = Y(d);
    }
    for (int m = (int)std::ceil(f0); m <= (int)std::floor(f1); m++) {
        const float x = X(m);
        dl->AddLine(ImVec2(x, a0.y), ImVec2(x, a1.y), grid);
        char b[16]; snprintf(b, sizeof b, "%+d", m);
        const float tw = ImGui::CalcTextSize(b).x;
        if (x - tw * 0.5f < lastX + 4 * gUi) continue;
        dl->AddText(ImVec2(x - tw * 0.5f, a1.y + 1), txt, b);
        lastX = x + tw * 0.5f;
    }
    if (!on || t.specDb.size() < 2) return;
    dl->PushClipRect(a0, a1, true);
    if (t.state > 0) {
        dl->AddLine(ImVec2(X(0), a0.y), ImVec2(X(0), a1.y), IM_COL32(200, 160, 70, 140));   // the vision carrier
        if (t.soundHz != 0 && t.soundSpacingMhz > 0) dl->AddLine(ImVec2(X(t.soundSpacingMhz), a0.y), ImVec2(X(t.soundSpacingMhz), a1.y), IM_COL32(110, 170, 220, 140));
    }
    std::vector<ImVec2> pts(t.specDb.size());
    for (size_t i = 0; i < pts.size(); i++) pts[i] = ImVec2(a0.x + (float)i / (float)(pts.size() - 1) * (a1.x - a0.x), Y(std::max(bot, std::min(top, t.specDb[i]))));
    dl->AddPolyline(pts.data(), (int)pts.size(), kTrace, 0, 1.4f);
    dl->PopClipRect();
}

// ---------------------------------------------------------------- the picture

// the picture goes to the texture (at its own size, or the enhanced size); the enhancer works on a worker thread on the newest picture
void showPixels(std::vector<uint32_t>& px, int w, int h, const std::shared_ptr<const AtvFrame>& f) {
    if (!S.img || S.imgW != w || S.imgH != h) {
        delete S.img;
        S.img = gGfx->createImage(w, h, 0xFF000000u);
        S.imgW = w; S.imgH = h;
    }
    S.adjust.load("atv");
    dect2::video::apply(px.data(), px.size(), S.adjust.adj);   // display only: the frame itself is not changed
    S.img->update(0, 0, w, h, px.data());
    S.enh.e.setSource("Analog TV frame");
    if (S.enh.e.on()) S.enh.feed(px.data(), w, h, false);
    S.frame = f;
}

void uploadFrame(App& a) {
    if (!live(a) || !gGfx) return;
    const bool venh = S.vLevel > 0;
    if (S.vJob.valid()) {   // a finished enhancement is shown; nothing is waited for
        if (S.vJob.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
        VEnhResult r = S.vJob.get();
        if (venh && r.src && r.rgba.size() >= (size_t)r.w * r.h * 4 && r.w > 0 && r.h > 0) {
            std::vector<uint32_t> px((size_t)r.w * r.h);
            memcpy(px.data(), r.rgba.data(), px.size() * 4);
            S.vSquare = r.w != r.src->width || r.h != r.src->height;
            showPixels(px, r.w, r.h, r.src);
        }
    }
    auto f = a.engine.atv().frame(S.frameSeq);
    if (!f || f->width <= 0 || f->height <= 0 || f->rgba.size() < (size_t)f->width * f->height * 4) return;
    if (!venh || f->untuned) {   // off (or the snow of an empty channel): the picture as it is
        S.vSquare = false; S.vReset = true;
        std::vector<uint32_t> px((size_t)f->width * f->height);
        memcpy(px.data(), f->rgba.data(), px.size() * 4);
        showPixels(px, f->width, f->height, f);
        return;
    }
    dect2::AtvEnhParams p;
    p.level = S.vLevel == 2 ? dect2::AtvEnhLevel::Full : dect2::AtvEnhLevel::Light;
    p.outHeight = S.vSize == 1 ? 720 : S.vSize == 2 ? 1080 : 0;
    const int mod = a.rx.atv.modulation;
    p.displayAspect = (mod >= 0 && mod <= 1) ? dect2::atvDisplayAspect(S.aspect[mod], a.rx.atv.wssText) : (double)f->width / f->height;
    p.temporal = S.vTemporal; p.spatial = S.vSpatial; p.chroma = S.vChroma; p.sharpen = S.vSharpen;
    p.deint = S.vDeint ? 1 : 0;
    p.mcDenoise = S.vMc ? 1 : 0;
    p.noiseSharpen = S.vNoiseSharp;
    p.keepParity = f->field & 1;
    if (S.vReset) { S.venh.reset(); S.vReset = false; }
    S.vJob = std::async(std::launch::async, [f, p]() {
        VEnhResult r;
        const auto t0 = std::chrono::steady_clock::now();
        if (!S.venh.process(f->rgba.data(), f->width, f->height, p, r.rgba, r.w, r.h)) { r.rgba = f->rgba; r.w = f->width; r.h = f->height; }
        S.vMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        r.src = f;
        return r;
    });
}

// The aspect the picture is shown with: the setting of the modulation, Auto from the WSS of line 23 (anamorphic 16:9). The NBTV pictures have their own shape.
float pictureAspect(const App& a) {
    const float own = S.img && S.imgH > 0 ? (float)S.imgW / S.imgH : 4.f / 3.f;
    if (S.vSquare) return own;   // the video enhancer made square pixels at the right shape (atv_enhance.h)
    const int mod = a.rx.atv.modulation;
    if (mod < 0 || mod > 1 || !live(a)) return own;
    return (float)dect2::atvDisplayAspect(S.aspect[mod], a.rx.atv.wssText);
}

void picture(App& a, ImVec2 box) {
    const bool on = live(a);
    const AtvTelemetry& t = a.rx.atv;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##atvpic", box);
    dl->AddRectFilled(p0, ImVec2(p0.x + box.x, p0.y + box.y), IM_COL32(0, 0, 0, 255));
    const float ar = pictureAspect(a);
    const dect2::AtvRect pr = dect2::atvPictureRect(ar, box.x, box.y, S.letterbox);
    const ImVec2 q0(p0.x + (float)pr.x, p0.y + (float)pr.y), q1(q0.x + (float)pr.w, q0.y + (float)pr.h);
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0) && S.img && S.frame) { a.videoOnly = true; if (!glfwGetWindowMonitor(gWindow)) toggleFullscreen(); }   // double-click: full screen (#326)
    if (ImGui::IsItemHovered() && S.img && S.frame) ImGui::SetTooltip("%s", tr("Double-click (or press F) for full screen, Esc to leave"));
    if (S.img && S.frame) {
        dl->AddImage(S.enh.texture(S.img)->texture(), q0, q1);
        if ((!on || t.state != 2) && !S.frame->untuned) dl->AddRectFilled(q0, q1, IM_COL32(0, 0, 0, 150));   // an old picture
    }
    const char* msg = nullptr;
    if (!a.engine.running()) msg = "stopped";
    else if (!on) msg = "starting";
    else if (t.state == 0) msg = "no signal";
    else if (t.state == 1) msg = "carrier found, waiting for sync";
    else if (!S.frame) msg = "waiting for a picture";
    if (msg && S.img && S.frame && S.frame->untuned && on && t.state != 2) {   // the snow is on show: the words go small in a corner
        dl->AddText(ImVec2(q0.x + 6 * gUi, q1.y - ImGui::GetTextLineHeight() - 4 * gUi), IM_COL32(230, 232, 235, 255), msg);
    } else if (msg) {
        const ImVec2 ts = ImGui::CalcTextSize(msg);
        dl->AddText(ImVec2(p0.x + (box.x - ts.x) * 0.5f, p0.y + (box.y - ts.y) * 0.5f), IM_COL32(170, 174, 178, 255), msg);
    }
}

std::string caption(const App& a) {
    const AtvTelemetry& t = a.rx.atv;
    if (!live(a) || t.system.empty()) return a.engine.running() ? "no standard found yet" : "stopped";
    char b[200];
    const double fr = S.frame ? S.frame->fieldRate : t.fieldHz;
    snprintf(b, sizeof b, "%s   %s   %.2f fields/s   %s", t.system.c_str(), t.colour ? (t.colourSystem.empty() ? "colour" : t.colourSystem.c_str()) : t.colourKiller ? "colour killed" : "monochrome", fr,
             S.deint == 1 ? "bob" : "weave");
    return b;
}

void tab(App& a) {
    loadState();
    uploadFrame(a);
    const bool on = live(a);
    const AtvTelemetry& t = a.rx.atv;
    const float W = ImGui::GetContentRegionAvail().x, H = ImGui::GetContentRegionAvail().y;
    // caption row: what it is, and the field mode
    ImGui::AlignTextToFramePadding();
    {   // the caption gives way to the two buttons on the right: cut short with "..." in a narrow tab (whole on hover)
        const float pillsX = W - 150 * gUi, x0 = ImGui::GetCursorPosX();
        ImGui::PushFont(a.mono, 0);
        const std::string cap = caption(a), shown = ellipsize(cap, std::max(40 * gUi, pillsX - x0 - 12 * gUi));
        ImGui::TextUnformatted(shown.c_str());
        ImGui::PopFont();
        if (shown != cap && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", cap.c_str());
    }
    ImGui::SameLine(std::max(ImGui::GetCursorPosX() + 20 * gUi, W - 150 * gUi));
    if (pillButton("Weave", S.deint == 0)) { S.deint = 0; plat::prefs().setI("atvDeint", 0); savePrefs(a); }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Both fields woven into one picture: sharp, but moving edges show combing.");
    ImGui::SameLine(0, 4 * gUi);
    if (pillButton("Bob", S.deint == 1)) { S.deint = 1; plat::prefs().setI("atvDeint", 1); savePrefs(a); }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("One field at a time, lines doubled: no combing, half the vertical detail.");
    {   // the video enhancer: one switch with a level and an output size; the sliders only under Advanced
        static const char* kLv[] = {"Off", "Light", "Full"};
        static const char* kSz[] = {"As received", "720p", "1080p"};
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(tr("Enhance video"));
        ImGui::SameLine();
        ImGui::SetNextItemWidth(90 * gUi);
        if (ImGui::BeginCombo("##atvvlv", kLv[S.vLevel])) {
            for (int i = 0; i < 3; i++) if (ImGui::Selectable(kLv[i], S.vLevel == i)) { S.vLevel = i; plat::prefs().setI("atvVEnh", i); }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Light: less noise, cheap. Full: also repairs combing, cleans colour edges, sharpens. Works live and on recordings."));
        ImGui::SameLine();
        ImGui::SetNextItemWidth(110 * gUi);
        if (ImGui::BeginCombo("##atvvsz", kSz[S.vSize])) {
            for (int i = 0; i < 3; i++) if (ImGui::Selectable(kSz[i], S.vSize == i)) { S.vSize = i; plat::prefs().setI("atvVEnhSize", i); }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Picture size: square pixels at 720 or 1080 lines, in the shape the picture has (4:3 or 16:9)."));
        if (S.vLevel > 0 && S.vMs > 0) { ImGui::SameLine(); ImGui::TextDisabled("%.0f ms", (double)S.vMs); }
        ImGui::SameLine();
        if (ImGui::SmallButton(S.vAdvanced ? "Advanced <" : "Advanced >")) S.vAdvanced = !S.vAdvanced;
        if (S.vAdvanced && S.vLevel > 0) {
            auto sl = [](const char* label, const char* key, float& v, const char* tip) {
                ImGui::SetNextItemWidth(120 * gUi);
                if (ImGui::SliderFloat(label, &v, 0.f, 2.f, "%.2f")) plat::prefs().setI(key, (long)std::lround(v * 100));
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tip);
            };
            sl("noise (time)##vt", "atvVEnhT", S.vTemporal, "How much earlier pictures are blended in where nothing moves. 1 = the level's setting, 0 = off.");
            sl("noise (space)##vs", "atvVEnhS", S.vSpatial, "Edge-preserving smoothing inside one picture (Full). 0 = off.");
            sl("colour edges##vc", "atvVEnhC", S.vChroma, "Pulls the colour back to the brightness edges (Full). 0 = off.");
            sl("sharpness##vh", "atvVEnhH", S.vSharpen, "Sharpening with noise coring and no ringing (Full). 0 = off.");
            sl("quiet sharpen##vn", "atvVEnhN", S.vNoiseSharp, tr("Extra sharpening that fades out as the noise rises and stops above a limit, so noise is not sharpened (Full). 0 = off."));
            if (ImGui::Checkbox(tr("Adaptive deinterlace##vdeint"), &S.vDeint)) plat::prefs().setI("atvVEnhD", S.vDeint ? 1 : 0);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Still parts keep the full picture; moving parts get their missing lines interpolated, so no combing."));
            if (ImGui::Checkbox(tr("Motion denoise##vmc"), &S.vMc)) plat::prefs().setI("atvVEnhM", S.vMc ? 1 : 0);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Less noise on weak signals: earlier pictures are blended in along the motion, so moving edges stay sharp. Off for strong signals."));
        }
    }
    S.enh.e.setSource("Analog TV frame");
    S.enh.controls("atvenh");
    const float rest = ImGui::GetContentRegionAvail().y;
    const bool side = W - rest * 4.f / 3.f > 300 * gUi;   // wide window: the scope goes beside the picture
    if (side) {
        const float sw = std::min(W * 0.4f, std::max(300.f * gUi, W - rest * 4.f / 3.f - 8 * gUi));
        picture(a, ImVec2(W - sw - 8 * gUi, rest));
        ImGui::SameLine(0, 8 * gUi);
        ImGui::BeginGroup();
        ImGui::TextDisabled("Line (composite)");
        lineScope(a, ImVec2(sw, std::min(190.f * gUi, rest * 0.4f)), on);
        ImGui::Spacing();
        kv(a, "video SNR", on ? num(true, "%.1f dB", t.snrDb) : "-", 96);
        kv(a, "sync", on ? num(true, "%.0f %%", t.syncQuality * 100) : "-", 96);
        kv(a, "burst", on && t.colour ? num(true, "%.0f %%", t.burstLevel * 100) : "-", 96);
        kv(a, "sound", on && t.soundPresent ? num(true, "%.0f dBFS", t.soundLevelDb) : "-", 96);
        kv(a, "detector", on ? (t.syncDetector ? "synchronous" : "envelope") : "-", 96);
        if (!t.wssText.empty()) kv(a, "picture format", t.wssText, 96);
        if (!t.captions.empty()) { ImGui::PushTextWrapPos(0); ImGui::TextDisabled("%s: %s", tr("captions"), t.captions.c_str()); ImGui::PopTextWrapPos(); }
        if (t.ttx && t.ttxPackets > 0 && ImGui::TreeNode(trw("Teletext"))) {
            static int page = 100;
            ImGui::SetNextItemWidth(90 * gUi); ImGui::InputInt("##atvttx", &page, 1, 10);
            const auto pages = t.ttx->pages();
            ImGui::SameLine(); ImGui::TextDisabled("%zu %s", pages.size(), tr("pages"));
            TtxPage pg; TtxGrid grid;
            if (t.ttx->page(page, pg)) { ttxRender(pg, grid); for (int r = 0; r < 25; r++) if (pg.rowMask & (1u << r)) ImGui::TextUnformatted(ttxRowText(grid, r).c_str()); }
            ImGui::TreePop();
        }
        { dect2::AtvGhost gh; gh.found = t.ghostFound; gh.delayUs = t.ghostDelayUs; gh.levelDb = t.ghostDb; kv(a, "ghost", on ? dect2::atvGhostText(gh) : "-", 96); }
        ImGui::EndGroup();
    } else {
        const float scopeH = std::min(150.f * gUi, rest * 0.3f);
        picture(a, ImVec2(W, rest - scopeH - 4 * gUi));
        lineScope(a, ImVec2(W, scopeH), on);
    }
}

// ---------------------------------------------------------------- the other hooks

void status(App& a) {
    const bool run = a.engine.running(), on = live(a);
    const AtvTelemetry& t = a.rx.atv;
    const SignalStats& st = a.spec.stats;
    const AdcStatus adc = classifyAdc(st.rmsDbfs, st.peak, st.clipFraction);
    StatusPanel panel;   // a tinted panel behind the status lines (they wrap in a narrow window)
    lamp("IQ", run ? (adc == AdcStatus::Overload ? 3 : (adc == AdcStatus::Good ? 1 : 2)) : 0, (int)Ic::Wave); flowNext(12 * gUi);
    lamp("Vision carrier", !on ? 0 : t.state >= 1 ? 1 : 0); flowNext(12 * gUi);
    lamp("Line sync", !on ? 0 : (t.state >= 1 && t.syncQuality > 0.8f) ? 1 : (t.state >= 1 && t.syncQuality > 0.2f) ? 2 : 0); flowNext(12 * gUi);
    lamp("Field sync", !on ? 0 : t.state == 2 ? 1 : t.state == 1 ? 2 : 0); flowNext(12 * gUi);
    lamp("Colour", !on ? 0 : t.colour ? 1 : t.colourKiller ? 2 : 0); flowNext(12 * gUi);
    lamp("Sound", !on ? 0 : t.soundPresent ? 1 : t.state >= 1 ? 2 : 0); flowNext(10 * gUi);
    ImGui::TextDisabled("|"); flowNext(10 * gUi);
    auto ro = [&](const char* label, const std::string& val) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", label); ImGui::SameLine(0, 5 * gUi);
        ImGui::PushFont(a.mono, 0); ImGui::TextUnformatted(val.c_str()); ImGui::PopFont();
        flowNext(15 * gUi);
    };
    char b[96];
    if (!on) { ro("State", run ? "starting" : "stopped"); return; }
    ro("System", t.system.empty() ? (t.state == 0 ? "searching" : "carrier found") : t.system);
    snprintf(b, sizeof b, "%.1f dB", t.snrDb); ro("Video SNR", b);
    snprintf(b, sizeof b, "%.0f %%", t.syncQuality * 100); ro("Sync", b);
    if (t.colour) { snprintf(b, sizeof b, "%.0f %%", t.burstLevel * 100); ro("Burst", b); }
    snprintf(b, sizeof b, "%llu / %llu", (unsigned long long)t.blocksOk, (unsigned long long)t.blocksBad); ro("Fields ok / bad", b);
}

void summary(const App& a, std::string& l1, std::string& l2) {
    const AtvTelemetry& t = a.rx.atv;
    l1 = "Analog TV";
    if (!live(a)) return;
    char b[120];
    if (t.system.empty()) { l2 = t.state == 0 ? "searching" : "carrier found"; return; }
    l1 = t.system;
    snprintf(b, sizeof b, "%s  video SNR %.0f dB  %s", t.state == 2 ? "locked" : "not locked", t.snrDb, t.colour ? t.colourSystem.c_str() : "no colour");
    l2 = b;
}

void panels(App& a) {
    const bool on = live(a);
    const AtvTelemetry& t = a.rx.atv;
    const float W = ImGui::GetContentRegionAvail().x, H = ImGui::GetContentRegionAvail().y;
    const float gap = 12 * gUi, plotH = std::max(60.f, H - ImGui::GetTextLineHeightWithSpacing() - 4);
    const float colW = std::max(120.f, (W - 3 * gap) / 3.f);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + gap * 0.5f);
    ImGui::BeginGroup();
    captionFit(colW, "Line (composite)");
    lineScope(a, ImVec2(colW, plotH), on);
    ImGui::EndGroup();
    ImGui::SameLine(0, gap);
    ImGui::BeginGroup();
    captionFit(colW, "Vertical interval (field sync)");
    vbiScope(a, ImVec2(colW, plotH), on);
    ImGui::EndGroup();
    ImGui::SameLine(0, gap);
    ImGui::BeginGroup();
    captionFit(colW, "Levels");
    kv(a, "sync depth", on ? num(true, "%.0f %%", t.syncDepthPct) : "-", 130);
    kv(a, "compression", on ? num(true, "%.0f %%", t.syncCompressionPct) : "-", 130);
    kv(a, "white peak", on ? num(true, "%.2f", t.whitePeak) : "-", 130);
    kv(a, "burst", on && t.colour ? num(true, "%.0f %%", t.burstLevel * 100) : "-", 130);
    kv(a, "burst phase", on && t.colour ? num(true, "%+.1f deg", t.chromaPhaseErrDeg) : "-", 130);
    kv(a, "carrier", on ? num(true, "%.1f dBFS", t.carrierDbfs) : "-", 130);
    kv(a, "C/N", on ? num(true, "%.1f dB", t.carrierToNoiseDb) : "-", 130);
    ImGui::EndGroup();
}

void receiver(App& a) {
    const bool on = live(a);
    if (!on) { ImGui::TextDisabled("%s", a.engine.running() ? "starting" : "stopped"); return; }
    const AtvTelemetry& t = a.rx.atv;
    const float W = ImGui::GetContentRegionAvail().x;
    const bool fmv = t.modulation == 1;   // FM video: no vision carrier; the whole input is the signal
    { ImGui::PushTextWrapPos(0); ImGui::TextDisabled(fmv ? "Spectrum of the input (dB, MHz from the centre)" : "Spectrum around the vision carrier (dB, MHz from the carrier)"); ImGui::PopTextWrapPos(); }
    spectrumScope(a, ImVec2(W, std::min(170.f * gUi, ImGui::GetContentRegionAvail().y * 0.35f)), on);
    ImGui::Spacing();
    char b[160];
    ImGui::BeginChild("##atv_kv", ImVec2(0, 0));
    if (ImGui::BeginTable("##atvkv", 2, ImGuiTableFlags_SizingStretchSame)) {
        ImGui::TableNextColumn();
        ImGui::TextDisabled("Standard");
        kv(a, "state", t.state == 2 ? "locked, decoding" : t.state == 1 ? (fmv ? "line sync" : "carrier and line sync") : (fmv ? "looking for lines" : "searching"));
        kv(a, "system", t.system.empty() ? "-" : t.system);
        kv(a, "colour system", t.colourSystem.empty() ? "-" : t.colourSystem + (t.colour ? "" : t.colourKiller ? " (burst too weak)" : ""));
        snprintf(b, sizeof b, "%d lines, %.3f fields/s", t.lines, t.fieldHz); kv(a, "raster", t.lines ? b : "-");
        if (fmv) {
            kv(a, "detector", "FM discriminator");
            ImGui::Spacing();
            ImGui::TextDisabled("FM video");
            kv(a, "sync tip", t.state == 0 ? "trying" : t.fmSyncLow ? "lowest frequency" : "highest frequency");
            snprintf(b, sizeof b, "%.1f dB", t.snrDb); kv(a, "video SNR", b);
            ImGui::Spacing();
            ImGui::TextDisabled("Sound");
            kv(a, "audio", "not decoded");
        } else {
        kv(a, "detector", t.syncDetector ? "synchronous" : "envelope");
        ImGui::Spacing();
        ImGui::TextDisabled("Carriers");
        snprintf(b, sizeof b, "%+.3f MHz", t.visionHz / 1e6); kv(a, "vision", b);
        if (t.soundHz != 0) snprintf(b, sizeof b, "%+.3f MHz (spacing %.2f MHz)", t.soundHz / 1e6, t.soundSpacingMhz); else snprintf(b, sizeof b, "not found");
        kv(a, "sound", b);
        snprintf(b, sizeof b, "%+.1f kHz", t.cfoHz / 1e3); kv(a, "offset", b);
        snprintf(b, sizeof b, "%.1f dBFS", t.carrierDbfs); kv(a, "carrier level", b);
        snprintf(b, sizeof b, "%.1f dB", t.carrierToNoiseDb); kv(a, "carrier / noise", b);
        snprintf(b, sizeof b, "%.1f dB", t.snrDb); kv(a, "video SNR", b);
        ImGui::Spacing();
        ImGui::TextDisabled("Sound");
        kv(a, "carrier", t.soundPresent ? "present" : "none");
        snprintf(b, sizeof b, "%.1f kHz", t.soundDevKhz); kv(a, "deviation", b);
        snprintf(b, sizeof b, "%.1f dBFS", t.soundLevelDb); kv(a, "audio level", b);
        }

        ImGui::TableNextColumn();
        { ImGui::PushTextWrapPos(0); ImGui::TextDisabled("Line and field sync"); ImGui::PopTextWrapPos(); }
        snprintf(b, sizeof b, "%.2f Hz  (%+.1f ppm)", t.lineHz, t.lineErrPpm); kv(a, "line rate", t.lineHz > 0 ? b : "-");
        snprintf(b, sizeof b, "%.0f %%", t.syncQuality * 100); kv(a, "sync found", b);
        snprintf(b, sizeof b, "%llu", (unsigned long long)t.lineCount); kv(a, "lines", b);
        snprintf(b, sizeof b, "%llu", (unsigned long long)t.fieldCount); kv(a, "fields", b);
        snprintf(b, sizeof b, "%llu", (unsigned long long)t.frameCount); kv(a, "pictures", b);
        snprintf(b, sizeof b, "%llu ok, %llu damaged", (unsigned long long)t.blocksOk, (unsigned long long)t.blocksBad); kv(a, "fields decoded", b);
        snprintf(b, sizeof b, "%d", t.fieldNo + 1); kv(a, "last field", b);
        ImGui::Spacing();
        ImGui::TextDisabled("Levels");
        snprintf(b, sizeof b, "%.1f %%", t.syncDepthPct); kv(a, "sync depth", b);
        snprintf(b, sizeof b, "%.1f %%", t.syncCompressionPct); kv(a, "sync compression", b);
        snprintf(b, sizeof b, "%.2f", t.whitePeak); kv(a, "white peak", b);
        snprintf(b, sizeof b, "%.0f %%", t.burstLevel * 100); kv(a, "burst", t.colour || t.colourKiller ? b : "-");
        snprintf(b, sizeof b, "%+.1f deg", t.chromaPhaseErrDeg); kv(a, "burst phase error", t.colour ? b : "-");
        ImGui::EndTable();
    }
    ImGui::EndChild();
    smart5AtvCard(a);   // round-5 smart checks (app/smart5, docs/SMART5-UI-3.9.md)
}

// Put the next control on the same line if it fits (the toolbar), else on the next one (the sidebar).
void nextIf(float w) { sameLineIf(w * gUi, 8 * gUi); }   // (it tested the room on the next line, so it never wrapped)
// the width of a control that follows a label: wanted, but never wider than what is left
float fit(float want) { return std::max(40.f * gUi, std::min(want * gUi, ImGui::GetContentRegionAvail().x - 6 * gUi)); }

void tuner(App& a, bool& retune) {
    loadState();
    ImGui::TextDisabled("Modulation"); ImGui::SameLine(0, 5 * gUi);
    ImGui::SetNextItemWidth(fit(130));
    static const char* const kModNames[] = {"AM (broadcast)", "FM video (FPV)", "NBTV / mechanical, AM", "NBTV / mechanical, FM"};
    const int curMod = a.atvNbtv ? 1 + a.atvNbtv : a.atvFm ? 1 : 0;
    if (ImGui::BeginCombo("##atvmod", kModNames[curMod])) {
        bool chg = false;
        for (int m = 0; m < 4; m++)
            if (ImGui::Selectable(kModNames[m], curMod == m) && curMod != m) {
                a.atvFm = m == 1; a.atvNbtv = m >= 2 ? m - 1 : 0; chg = true;
                if (a.devices[a.devIdx].kind == DeviceInfo::Synthetic) {   // on the test signal the signal and the receiver stay together
                    int& so = a.tune.synth.modeOpt[0];
                    so = m == 1 ? 15 : m == 2 ? 13 : m == 3 ? 14 : (so >= 13 ? 0 : so);
                }
            }
        ImGui::EndCombo();
        if (chg) {   // the radio runs at another rate: open it again
            savePrefs(a);
            if (a.engine.running()) startReceiver(a); else applyBandwidth(a);
        }
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("AM: broadcast TV, a vision carrier with a sound carrier (PAL, SECAM, NTSC), negative or positive modulation.\nFM video: analog FPV and video links (5.8 GHz, 1.2 GHz): the picture is the frequency of the carrier.\nNeeds 20 Msps, 17 MHz of the radio's band; the polarity is found by itself. The sound is not decoded yet.\nNBTV / mechanical: Narrow Bandwidth Television (32 lines, 12.5 pictures a second) or another mechanical line count,\nsent as the audio of an AM or narrow FM transmitter: tune the transmitter to the centre (within 50 kHz).");
    if (!a.atvFm && !a.atvNbtv) { nextIf(150); if (tvChannelCombo(a)) retune = true; }   // the analog channels of the region (the centre of the channel is tuned)
    if (a.atvNbtv) {
        nextIf(240);
        ImGui::TextDisabled("Lines"); ImGui::SameLine(0, 5 * gUi);
        ImGui::SetNextItemWidth(fit(90));
        int ln = a.atvNbtvLines;
        if (ImGui::SliderInt("##nbtvlines", &ln, 24, 240)) { a.atvNbtvLines = ln; savePrefs(a); }
        nextIf(200);
        ImGui::TextDisabled("Pictures/s"); ImGui::SameLine(0, 5 * gUi);
        ImGui::SetNextItemWidth(fit(90));
        float fp = a.atvNbtvFps;
        if (ImGui::SliderFloat("##nbtvfps", &fp, 1.f, 30.f, "%.2f")) { a.atvNbtvFps = fp; savePrefs(a); }
        nextIf(120);
        if (ImGui::Button("NBTV 32")) { a.atvNbtvLines = 32; a.atvNbtvFps = 12.5f; savePrefs(a); }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The NBTV Association's standard: 32 lines, 12.5 pictures a second, vertical scan, 2:3.");
        return;
    }
    nextIf(240);
    ImGui::TextDisabled("System"); ImGui::SameLine(0, 5 * gUi);
    ImGui::SetNextItemWidth(fit(84));
    if (ImGui::BeginCombo("##atvsys", S.sysHint < 0 ? "automatic" : kSysNames[S.sysHint])) {
        if (ImGui::Selectable("automatic", S.sysHint < 0)) S.sysHint = -1;
        for (int i = 0; i < kAtvSysCount; i++) if (ImGui::Selectable(kSysNames[i], S.sysHint == i)) S.sysHint = i;
        ImGui::EndCombo();
        const bool wide = S.sysHint == kAtvE;
        if (wide != a.atvWide) {   // system E: 20 Msps for its 14 MHz channel
            a.atvWide = wide;
            if (a.engine.running()) startReceiver(a); else applyBandwidth(a);
        }
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("The television system: it sets the line count, the polarity, the sound spacing and the channel layout.\nAutomatic finds it from the line rate, the polarity (negative, or positive as in A, C, E and L) and the sound carrier.\nH and K' (wider vestigial sideband than B/G and D/K) are found only when chosen. E needs 20 Msps.");
    nextIf(240);
    ImGui::TextDisabled("Colour"); ImGui::SameLine(0, 5 * gUi);
    ImGui::SetNextItemWidth(fit(84));
    if (ImGui::BeginCombo("##atvcol", S.colHint < 0 ? "automatic" : kColNames[S.colHint])) {
        if (ImGui::Selectable("automatic", S.colHint < 0)) S.colHint = -1;
        for (int i = 0; i < 4; i++) if (ImGui::Selectable(kColNames[i], S.colHint == i)) S.colHint = i;
        ImGui::EndCombo();
    }
}

void decoder(App& a, bool&) {
    loadState();
    ImGui::Checkbox("Colour", &S.colourOn);
    ImGui::Checkbox(tr("3-D comb (still pictures)"), &S.comb3d);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Takes colour from the frame before where the picture is still, so it is cut cleanly. Moving parts keep the normal comb. Off by default."));
    nextIf(120);
    bool env = S.detector == 1;
    if (ImGui::Checkbox("Envelope detector", &env)) S.detector = env ? 1 : 0;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Always use the envelope detector. The default locks to the carrier (synchronous detection), which\nsurvives ghosts and overmodulation better, and falls back to the envelope detector by itself.");
    ImGui::TextDisabled("Saturation"); ImGui::SameLine(0, 5 * gUi); ImGui::SetNextItemWidth(fit(90));
    ImGui::SliderFloat("##atvsat", &S.saturation, 0.f, 2.f, "%.2f");
    nextIf(240);
    if (S.adjust.controls("atv", fit(90))) S.frameSeq = 0;   // the newest frame again, so a still picture changes at once
    {
        static const char* const kDn[5] = {"Automatic", "Off", "Light", "Medium", "Strong"};
        ImGui::TextDisabled("Noise reduction"); ImGui::SameLine(0, 5 * gUi); ImGui::SetNextItemWidth(fit(110));
        if (ImGui::BeginCombo("##atvdn", kDn[S.denoise + 1])) {
            for (int i = -1; i <= 3; i++) if (ImGui::Selectable(kDn[i + 1], S.denoise == i)) { S.denoise = i; plat::prefs().setI("atvDenoise", i); }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", "Averages the pictures to hide noise. Automatic does it when the signal is weak: a still picture then builds up slowly, while moving parts are drawn at once.\nOff draws every picture as it arrives, at the same speed whatever the content.");
        nextIf(240);
    }
    if (ImGui::Checkbox("Show snow when there is no picture", &S.snow)) { plat::prefs().setI("atvSnow", S.snow ? 1 : 0); }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Without a picture signal, draw the noise of the channel as a TV does with no station (snow) instead of nothing.\nA weak carrier shows up in it before the picture locks. Off by default.");
    if (a.rx.atv.modulation == 0 || a.rx.atv.modulation == 1) {   // not the NBTV pictures, which have their own shape
        static const char* const kAspects[3] = {"Auto", "4:3", "16:9"};
        int& asp = S.aspect[a.rx.atv.modulation];
        static const char* const kAspectKeys[2] = {"atvAspect0", "atvAspect1"};
        ImGui::TextDisabled("Aspect"); ImGui::SameLine(0, 5 * gUi); ImGui::SetNextItemWidth(fit(90));
        if (ImGui::BeginCombo("##atvasp", kAspects[std::clamp(asp, 0, 2)])) {
            for (int i = 0; i < 3; i++) if (ImGui::Selectable(kAspects[i], asp == i)) { asp = i; plat::prefs().setI(kAspectKeys[a.rx.atv.modulation], i); savePrefs(a); }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The shape of the picture on screen, saved for this kind of signal (AM or FM video). 16:9 stretches an anamorphic picture, as an Icom IC-905 sends it,\nback to its width. Auto follows the wide screen signalling (line 23, 625 lines) when the transmitter sends it, else 4:3.");
    }
    {
        static const char* const kLb[3] = {"Automatic", "On", "Off"};
        ImGui::TextDisabled("Letterbox"); ImGui::SameLine(0, 5 * gUi); ImGui::SetNextItemWidth(fit(90));
        if (ImGui::BeginCombo("##atvlb", kLb[std::clamp(S.letterbox, 0, 2)])) {
            for (int i = 0; i < 3; i++) if (ImGui::Selectable(kLb[i], S.letterbox == i)) { S.letterbox = i; plat::prefs().setI("atvLetterbox", i); savePrefs(a); }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", "Black bars around the picture in the window. On keeps the picture's shape, with bars where the window is another shape. Off fills the window.\nAutomatic: a 16:9 picture fills the window, a 4:3 picture keeps its shape with bars at the sides.");
    }
    ImGui::TextDisabled("Sound"); ImGui::SameLine(0, 5 * gUi); ImGui::SetNextItemWidth(fit(130));
    if (ImGui::BeginCombo("##atvsnd", S.soundSys == 0 ? "Automatic" : "FM / AM carrier only")) {
        if (ImGui::Selectable("Automatic", S.soundSys == 0)) S.soundSys = 0;
        if (ImGui::Selectable("FM / AM carrier only", S.soundSys == 1)) S.soundSys = 1;
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Automatic: NICAM-728 digital sound or A2 two-carrier sound (stereo, two languages) when the channel has it, else the FM or AM sound.");
    {   // FM sound noise gate: off by default, it also mutes speech at weak signals; the click suppressor always runs
        bool g = S.sndGate;
        ImGui::SameLine(0, 5 * gUi);
        if (ImGui::Checkbox(tr("Sound noise gate"), &g)) { S.sndGate = g; plat::prefs().setI("atvSndGate", g ? 1 : 0); }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Mutes the FM sound between words, where only noise is left. Off keeps all sound. At weak signals it can also mute speech."));
        bool p = S.sndPll;
        ImGui::SameLine(0, 5 * gUi);
        if (ImGui::Checkbox(tr("Weak FM sound"), &p)) { S.sndPll = p; plat::prefs().setI("atvSndPll", p ? 1 : 0); }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Demodulates the FM sound with a phase-locked loop instead of the discriminator, which can keep the sound at weaker signals. Off keeps the classic demodulator."));
    }
    nextIf(280);
    ImGui::TextDisabled("Two languages"); ImGui::SameLine(0, 5 * gUi); ImGui::SetNextItemWidth(fit(90));
    if (ImGui::BeginCombo("##atvdual", S.dualCh == 0 ? "First" : "Second")) {
        if (ImGui::Selectable("First", S.dualCh == 0)) { S.dualCh = 0; plat::prefs().setI("atvDualCh", 0); }
        if (ImGui::Selectable("Second", S.dualCh == 1)) { S.dualCh = 1; plat::prefs().setI("atvDualCh", 1); }
        ImGui::EndCombo();
    }
    nextIf(240);
    ImGui::TextDisabled("Tint"); ImGui::SameLine(0, 5 * gUi); ImGui::SetNextItemWidth(fit(90));
    ImGui::SliderFloat("##atvhue", &S.hue, -30.f, 30.f, "%.0f deg");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Hue adjustment, used by NTSC only (PAL and SECAM correct themselves).");
}

// The test signal: see atv_gen.h for what each option means. The first row has what is changed most; the rest is in a pop-up.
void synth(App& a, bool& changed) {
    SynthConfig& sc = a.tune.synth;
    auto combo = [&](const char* id, int& v, std::initializer_list<const char*> names, float w) {
        ImGui::SetNextItemWidth(w * gUi);
        int i = 0; const char* cur = "";
        for (const char* n : names) { if (i == v) cur = n; i++; }
        if (ImGui::BeginCombo(id, cur)) {
            i = 0;
            for (const char* n : names) { if (ImGui::Selectable(n, v == i)) { v = i; changed = true; } i++; }
            ImGui::EndCombo();
        }
    };
    ImGui::TextDisabled("system"); ImGui::SameLine(0, 5 * gUi);
    const int sysBefore = sc.modeOpt[0];
    combo("##tsys", sc.modeOpt[0], {"B/G", "B (7 MHz)", "I", "D/K", "M", "N", "A (405)", "C", "E (819)", "H", "K'", "L", "L'", "NBTV, AM", "NBTV, FM", "FM-ATV (23 cm, 625)"}, 90);
    if (sc.modeOpt[0] != sysBefore) {   // the receiver follows the signal: FM, NBTV and system E need another modulation and rate
        SynthConfig prev = sc; prev.modeOpt[0] = sysBefore;
        const int rcBefore = atvRxForSynth(prev).rateClass();
        atvFollowSynth(a);
        if (atvRxForSynth(sc).rateClass() != rcBefore && a.devices[a.devIdx].kind == DeviceInfo::Synthetic) {   // another radio rate: open it again (this also sends the new tuning)
            if (a.engine.running()) startReceiver(a); else applyBandwidth(a);
            changed = false;
        } else changed = true;
    }
    if (sc.modeOpt[0] == 13 || sc.modeOpt[0] == 14) {   // NBTV: the line count of the test signal (0 = 32) instead of the colour
        nextIf(180);
        ImGui::TextDisabled("lines"); ImGui::SameLine(0, 5 * gUi); ImGui::SetNextItemWidth(90 * gUi);
        int ln = sc.modeOpt[1] > 0 ? sc.modeOpt[1] : 32;
        if (ImGui::SliderInt("##tnl", &ln, 24, 240)) { sc.modeOpt[1] = ln == 32 ? 0 : ln; atvFollowSynth(a); changed = true; }
    } else {
    nextIf(180);
    ImGui::TextDisabled("colour"); ImGui::SameLine(0, 5 * gUi);
    combo("##tcol", sc.modeOpt[1], {"by system", "PAL", "NTSC", "SECAM", "none"}, 90);
    }
    nextIf(190);
    ImGui::TextDisabled("C/N"); ImGui::SameLine(0, 5 * gUi); ImGui::SetNextItemWidth(100 * gUi);
    float cn = (float)std::min(sc.snrDb, 60.0);
    if (ImGui::SliderFloat("##tcn", &cn, 8, 60, cn >= 60 ? "no noise" : "%.0f dB")) { sc.snrDb = cn >= 60 ? 100 : cn; changed = true; }
    nextIf(200);
    ImGui::TextDisabled("CFO"); ImGui::SameLine(0, 5 * gUi); ImGui::SetNextItemWidth(100 * gUi);
    float cfo = (float)(sc.cfoHz / 1e3);
    if (ImGui::SliderFloat("##tcfo", &cfo, -100, 100, "%.0f kHz")) { sc.cfoHz = cfo * 1e3; changed = true; }
    nextIf(90);
    if (ImGui::Button("More...")) ImGui::OpenPopup("##atvmore");
    if (ImGui::BeginPopup("##atvmore")) {
        ImGui::TextDisabled("picture"); ImGui::SameLine(110 * gUi);
        combo("##tpic", sc.modeOpt[2], {"test card", "colour bars", "grey ramp"}, 120);
        ImGui::TextDisabled("sound"); ImGui::SameLine(110 * gUi);
        int snd = sc.modeOpt[3] & 7, snd2 = sc.modeOpt[3] >> 3;
        combo("##tsnd", snd, {"tone, with gaps", "melody", "carrier only", "no carrier", "steady tone"}, 120);
        ImGui::TextDisabled("second sound"); ImGui::SameLine(110 * gUi);
        combo("##tsnd2", snd2, {"none", "A2 stereo", "A2 two languages", "A2 mono (pilot)", "NICAM stereo", "NICAM two languages"}, 120);
        sc.modeOpt[3] = snd | (snd2 << 3);
        ImGui::TextDisabled("hum"); ImGui::SameLine(110 * gUi);
        combo("##thum", sc.modeOpt[4], {"off", "50 Hz", "60 Hz"}, 120);
        bool ghost = sc.echoDb != 0;
        if (ImGui::Checkbox("ghost", &ghost)) { sc.echoDb = ghost ? 18 : 0; changed = true; }
        if (ghost) {
            ImGui::TextDisabled("strength"); ImGui::SameLine(110 * gUi); ImGui::SetNextItemWidth(120 * gUi);
            float e = (float)sc.echoDb;
            if (ImGui::SliderFloat("##techo", &e, 6, 40, "-%.0f dB")) { sc.echoDb = e; changed = true; }
            ImGui::TextDisabled("delay"); ImGui::SameLine(110 * gUi); ImGui::SetNextItemWidth(120 * gUi);
            float d = sc.modeVal[2] > 0 ? (float)sc.modeVal[2] : 1.5f;
            if (ImGui::SliderFloat("##tedl", &d, 0.2f, 8.f, "%.1f us")) { sc.modeVal[2] = d; changed = true; }
        }
        ImGui::TextDisabled("sync compression"); ImGui::SameLine(110 * gUi); ImGui::SetNextItemWidth(120 * gUi);
        float sc1 = (float)sc.modeVal[1];
        if (ImGui::SliderFloat("##tcomp", &sc1, 0, 80, "%.0f %%")) { sc.modeVal[1] = sc1; changed = true; }
        ImGui::EndPopup();
    }
}

// the right-hand list: there is one channel
void list(App& a) {
    const AtvTelemetry& t = a.rx.atv;
    if (!live(a)) { { ImGui::PushTextWrapPos(0); ImGui::TextDisabled(a.engine.running() ? "starting" : "start the receiver to see the channel"); ImGui::PopTextWrapPos(); } return; }
    if (t.system.empty()) { { ImGui::PushTextWrapPos(0); ImGui::TextDisabled(t.state == 0 ? "searching for a vision carrier" : "carrier found, identifying the system"); ImGui::PopTextWrapPos(); } return; }
    kv(a, "system", t.system, 90);
    kv(a, "colour", t.colour ? t.colourSystem : t.colourKiller ? "burst too weak" : "none", 90);
    char b[96];
    snprintf(b, sizeof b, "%.1f dB", t.snrDb); kv(a, "video SNR", b, 90);
    if (t.modulation >= 2) kv(a, "sound", "none (the audio is the picture)", 90);
    else if (!t.soundSystem.empty() && t.soundSystem != "FM" && t.soundSystem.compare(0, 2, "FM") != 0) kv(a, "sound", t.soundSystem, 90);
    else if (t.soundHz != 0 && t.soundDevKhz <= 0.01f && t.soundPresent) kv(a, "sound", "AM", 90);
    else if (t.soundHz != 0) { snprintf(b, sizeof b, "FM, %.1f kHz dev.", t.soundDevKhz); kv(a, "sound", t.soundPresent ? b : "carrier only", 90); }
    else kv(a, "sound", "none found", 90);
    ImGui::Spacing();
    ImGui::PushTextWrapPos(0);
    ImGui::TextDisabled("Tune the centre of the channel (or the vision carrier itself); the vision carrier is found by itself. NICAM-728 and A2 sound are decoded when the channel has them.");
    ImGui::PopTextWrapPos();
}

void meters(const App& a, std::vector<ModeMeter>& out) {
    const bool on = live(a);
    const AtvTelemetry& t = a.rx.atv;
    out.push_back({"VIDEO SNR  dB", "%.1f", on ? t.snrDb : 0, 0, 50, !on ? 0 : t.snrDb >= 35 ? 1 : t.snrDb >= 25 ? 2 : 3});
    out.push_back({"CARRIER  dBFS", "%.1f", on ? t.carrierDbfs : -100, -80, 0, !on ? 0 : t.carrierDbfs > -3 ? 3 : t.carrierDbfs > -50 ? 1 : 2});
    out.push_back({"SYNC FOUND  %", "%.0f", on ? t.syncQuality * 100 : 0, 0, 100, !on ? 0 : t.syncQuality > 0.9f ? 1 : t.syncQuality > 0.5f ? 2 : 3});
    out.push_back({"BURST  %", "%.0f", on && t.colour ? t.burstLevel * 100 : 0, 0, 150, !on ? 0 : t.colour ? (t.burstLevel > 0.5f ? 1 : 2) : 0});
    out.push_back({"SYNC DEPTH  %", "%.0f", on ? t.syncDepthPct : 0, 0, 40, !on ? 0 : t.syncDepthPct > 20 ? 1 : 2});
    out.push_back({"SOUND  dBFS", "%.1f", on ? t.soundLevelDb : -100, -80, 0, !on ? 0 : t.soundPresent ? 1 : 2});
}

} // namespace

void atvFollowSynth(App& a) {
    if (a.devices.empty() || a.devIdx < 0 || a.devIdx >= (int)a.devices.size() || a.devices[a.devIdx].kind != DeviceInfo::Synthetic) return;   // only the test signal
    const AtvSynthRx r = atvRxForSynth(a.tune.synth);
    a.atvFm = r.fm; a.atvNbtv = r.nbtv; a.atvWide = r.wide;
    if (r.nbtv) { a.atvNbtvLines = r.lines; a.atvNbtvFps = r.fps; }
}

// The video-only view (double-click, F) draws instead of the tab, so it takes the new frames itself: without this the picture, and the
// snow of an empty channel, stood still in full screen (#239)
bool atvFullPicture(App& a, ImVec2 disp) {
    loadState();
    uploadFrame(a);
    if (!S.img || !S.frame) return false;
    const float ar = pictureAspect(a);
    const dect2::AtvRect pr = dect2::atvPictureRect(ar, disp.x, disp.y, S.letterbox);
    const ImVec2 sz((float)pr.w, (float)pr.h), q0((float)pr.x, (float)pr.y);
    ImGui::SetCursorPos(q0);
    ImGui::Image(S.enh.texture(S.img)->texture(), sz);
    return true;
}
bool atvHasPicture() { return S.img && S.frame; }

extern const ModeUi kAtvUi;
const ModeUi kAtvUi = {
    .sideTitle = "CHANNEL",
    .tabName = "Video",
    .tabIcon = Ic::Tv,
    .tab = tab,
    .receiver = receiver,
    .stream = false,
    .list = list,
    .panels = panels,
    .status = status,
    .summary = summary,
    .tuner = tuner,
    .decoder = decoder,
    .synth = synth,
    .tick = tick,
    .meters = meters,
};
