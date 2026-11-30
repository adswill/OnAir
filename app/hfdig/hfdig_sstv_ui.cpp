// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// HF digital, the SSTV view of the main tab (called by hfdig_ui.cpp): the picture being received (scaled to fit, aspect kept) with a
// progress bar and the mode and slant under it; beside it (under it in a narrow pane) the last finished pictures as thumbnails to click,
// Save (PNG) and Clear, and "Save every picture" (PNG files in <data folder>/sstv/, named by the time and the mode).
#include "../panels/picsave_ui.h"
#include "../state/picsave.h"
#include "app.h"
#include "panels/gallery.h"
#include "panels/enhance_ui.h"
#include "gfx/gfx.h"
#include "ui/icons.h"
#include "platform/platform.h"
#include "dect2/hfdig/hfdig_tel.h"
#include "dect2/audio/hf_demod.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace {

using dect2::HfdigSstvImage;

struct Item {
    std::shared_ptr<const HfdigSstvImage> im;
    gfx::Image* tex = nullptr;
};

struct State {
    bool loaded = false;
    bool noise = true;                 // "Reduce noise": the picture filter (saved in prefs)
    bool autoSave = false;
    std::vector<Item> items;             // finished pictures, newest first
    int sel = -1;                        // -1: the live picture, else an index into items
    gfx::Image* live = nullptr;
    int liveW = 0, liveH = 0;
    uint64_t liveSeq = ~0ull;
    uint64_t lastId = 0;                 // newest finished picture taken into the list
    uint64_t hideId = 0;                 // the live picture the user cleared
    std::string msg;
    enhui::LiveTex enh;                  // the Enhance control: the picture on show, enhanced
    const void* enhIm = nullptr;         // the picture last given to it
    uint64_t enhSeq = ~0ull;
    int modeSel = -1;                    // the Mode list: -1 Auto, else a table index
    float slant = 0, shift = 0;          // the Adjust sliders (ppm, pixels) of the picture adjId
    uint64_t adjId = 0;
};
State S;

void toRgba(const HfdigSstvImage& im, std::vector<uint32_t>& px) {
    px.resize((size_t)im.width * im.height);
    for (size_t i = 0; i < px.size() && i * 3 + 2 < im.rgb.size(); i++)
        px[i] = 0xFF000000u | ((uint32_t)im.rgb[i * 3 + 2] << 16) | ((uint32_t)im.rgb[i * 3 + 1] << 8) | im.rgb[i * 3];
}

gfx::Image* makeTexture(const HfdigSstvImage& im) {
    if (!gGfx || im.width <= 0 || im.height <= 0) return nullptr;
    std::vector<uint32_t> px;
    toRgba(im, px);
    gfx::Image* t = gGfx->createImage(im.width, im.height, 0xFF000000u);
    if (t) t->update(0, 0, im.width, im.height, px.data());
    return t;
}

std::string fileFor(const HfdigSstvImage& im) {
    char ts[32];
    const time_t tt = (time_t)im.unixTime;
    struct tm lt;
#ifdef _WIN32
    localtime_s(&lt, &tt);
#else
    localtime_r(&tt, &lt);
#endif
    strftime(ts, sizeof ts, "%Y%m%d-%H%M%S", &lt);
    std::string m = im.mode;
    for (char& c : m) if (c == ' ') c = '-';
    return std::string(ts) + "-" + m + ".png";
}

void writeSstvPng(const HfdigSstvImage& im, const std::string& path);

void savePng(const HfdigSstvImage& im) {
    if (im.width <= 0 || im.rgb.size() < (size_t)im.width * im.height * 3) return;
    const std::string dir = plat::dataDir() + "/sstv";
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(reinterpret_cast<const char8_t*>(dir.c_str())), ec);
    writeSstvPng(im, dir + "/" + fileFor(im));
}

// a finished picture, where the user picks (the save icon on its thumbnail)
void savePngAs(const HfdigSstvImage& im) {   // into the "Save pictures to" folder (<folder>/SSTV/<date>-<time>-SSTV.png), said in words
    if (im.width <= 0 || im.rgb.size() < (size_t)im.width * im.height * 3) return;
    std::vector<uint8_t> rgba((size_t)im.width * im.height * 4);
    for (size_t i = 0; i < (size_t)im.width * im.height; i++) {
        rgba[i * 4] = im.rgb[i * 3]; rgba[i * 4 + 1] = im.rgb[i * 3 + 1]; rgba[i * 4 + 2] = im.rgb[i * 3 + 2]; rgba[i * 4 + 3] = 255;
    }
    picui::saveRgba("SSTV", time(nullptr), rgba.data(), im.width, im.height);
}

void writeSstvPng(const HfdigSstvImage& im, const std::string& path) {
    std::vector<uint8_t> rgba((size_t)im.width * im.height * 4);
    for (size_t i = 0; i < (size_t)im.width * im.height; i++) {
        rgba[i * 4] = im.rgb[i * 3]; rgba[i * 4 + 1] = im.rgb[i * 3 + 1]; rgba[i * 4 + 2] = im.rgb[i * 3 + 2]; rgba[i * 4 + 3] = 255;
    }
    S.msg = gfx::writePng(path.c_str(), rgba.data(), im.width, im.height) ? "saved " + path : "could not write " + path;
}

void dropItem(Item& it) { delete it.tex; it.tex = nullptr; }

// takes the pictures that finished since the last frame into the list, updates the live texture
void update(const dect2::HfdigSstvTelemetry& t) {
    if (!S.loaded) { S.loaded = true; S.autoSave = plat::prefs().getB("hfdigSstvAutoSave", false); S.noise = plat::prefs().getB("hfdigSstvNoiseFilter", true); S.enh.e.setSource("SSTV"); }
    for (size_t k = t.history.size(); k-- > 0;) {
        const auto& h = t.history[k];
        if (!h || h->id <= S.lastId) continue;
        S.lastId = h->id;
        if (h->supersedes) for (size_t q = 0; q < S.items.size(); q++) if (S.items[q].im && S.items[q].im->id == h->supersedes) {
            dropItem(S.items[q]); S.items.erase(S.items.begin() + (long)q);
            if (S.sel == (int)q) S.sel = -1; else if (S.sel > (int)q) S.sel--;
            break;
        }
        Item it;
        it.im = h;
        it.tex = makeTexture(*h);
        S.items.insert(S.items.begin(), it);
        if (S.sel >= 0) S.sel++;
        if (S.autoSave) savePng(*h);
        if (h->width > 0 && h->rgb.size() >= (size_t)h->width * h->height * 3) {
            gallery::Meta gm; gm.detail = h->mode + (h->complete ? "" : " (incomplete)");
            gallery::publishRgb("sstv-" + std::to_string((long long)h->unixTime) + "-" + std::to_string(h->id), "SSTV", (double)h->unixTime, h->width, h->height, h->rgb.data(), gm);
        }
        while (S.items.size() > (size_t)dect2::kSstvHistory) { dropItem(S.items.back()); S.items.pop_back(); if (S.sel >= (int)S.items.size()) S.sel = -1; }
    }
    if (t.image && t.imageSeq != S.liveSeq && gGfx) {
        S.liveSeq = t.imageSeq;
        const HfdigSstvImage& im = *t.image;
        if (im.width > 0 && im.height > 0) {
            if (!S.live || S.liveW != im.width || S.liveH != im.height) {
                delete S.live;
                S.live = gGfx->createImage(im.width, im.height, 0xFF000000u);
                S.liveW = im.width; S.liveH = im.height;
            }
            std::vector<uint32_t> px;
            toRgba(im, px);
            if (S.live) S.live->update(0, 0, im.width, im.height, px.data());
        }
    }
}

void drawFit(ImDrawList* dl, gfx::Image* tex, int w, int h, ImVec2 p0, ImVec2 box) {
    const float z = std::min(box.x / (float)w, box.y / (float)h);
    const float iw = w * z, ih = h * z;
    const ImVec2 q0(p0.x + (box.x - iw) * 0.5f, p0.y + (box.y - ih) * 0.5f);
    dl->AddImage(tex->texture(), q0, ImVec2(q0.x + iw, q0.y + ih));
}

void picture(dect2::HfdigSstvTelemetry const& t, bool running, ImVec2 size) {
    const bool showLive = S.sel < 0;
    const HfdigSstvImage* im = showLive ? t.image.get() : (S.sel < (int)S.items.size() ? S.items[(size_t)S.sel].im.get() : nullptr);
    gfx::Image* tex = showLive ? S.live : (S.sel < (int)S.items.size() ? S.items[(size_t)S.sel].tex : nullptr);
    if (showLive && im && im->id == S.hideId) { im = nullptr; tex = nullptr; }
    if (im && tex) {   // the enhancement of the picture on show (the live one while it builds: the cheap preview path)
        const uint64_t seq = showLive ? t.imageSeq : (uint64_t)S.sel;
        if (im != S.enhIm || seq != S.enhSeq) {
            S.enhIm = im; S.enhSeq = seq;
            std::vector<uint32_t> px;
            toRgba(*im, px);
            S.enh.e.setSaveName(fileFor(*im).insert(fileFor(*im).size() - 4, "-enhanced"));
            S.enh.feed(px.data(), im->width, im->height, !showLive || t.lines >= im->height);
        }
        tex = S.enh.texture(tex);
    }
    const float textH = ImGui::GetFrameHeightWithSpacing() * 2;
    const ImVec2 box(size.x, std::max(40.f, size.y - textH));
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p0, ImVec2(p0.x + box.x, p0.y + box.y), IM_COL32(18, 19, 21, 255));
    ImGui::Dummy(box);
    if (im && tex) {
        drawFit(dl, tex, im->width, im->height, p0, box);
    } else {
        const std::string msg = ellipsize(!running ? "start the receiver" : "waiting for a picture (VIS header, or the line sync pulses)", box.x - 12 * gUi);
        const ImVec2 ts = ImGui::CalcTextSize(msg.c_str());
        dl->AddText(ImVec2(p0.x + std::max(4.f, (box.x - ts.x) * 0.5f), p0.y + box.y * 0.5f), IM_COL32(150, 154, 158, 255), msg.c_str());
    }
    // progress and the mode
    const int lines = showLive ? t.lines : (im ? im->lines : 0);
    const int total = im ? im->height : t.height;
    const float frac = total > 0 ? std::min(1.f, (float)lines / (float)total) : 0.f;
    char ov[48];
    snprintf(ov, sizeof ov, "%d / %d lines", lines, total);
    ImGui::ProgressBar(frac, ImVec2(box.x, 0), ov);
    if (im) S.enh.controls("sstvenh");
    ImGui::PushTextWrapPos(0);
    if (im) {
        const double slant = showLive ? t.slantPpm : im->slantPpm;
        if (showLive && t.visCode >= 0) ImGui::TextDisabled("%s, VIS %d, slant %+.0f ppm, tuning %+.0f Hz", im->mode.c_str(), t.visCode, slant, t.offsetHz);
        else if (showLive) ImGui::TextDisabled("%s (no VIS header: from the line period), slant %+.0f ppm", im->mode.c_str(), slant);
        else ImGui::TextDisabled("%s, %dx%d, slant %+.0f ppm%s", im->mode.c_str(), im->width, im->height, slant, im->complete ? "" : ", cut off");
    }
    ImGui::PopTextWrapPos();
}

// Start / Stop by hand, the Mode list (Auto + every mode) and Adjust (slant, shift) of the picture on show
void manualControls(App& a, const dect2::HfdigSstvTelemetry& t, bool wrap) {
    const bool rxing = t.state == 1;
    ImGui::BeginDisabled(rxing || !a.engine.running());
    if (ImGui::Button("Start")) a.engine.hfdig().sstvManualStart(S.modeSel >= 0 ? S.modeSel : (t.modeIndex >= 0 ? t.modeIndex : 0));
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Begin a picture now in the chosen mode, without the VIS header.");
    if (wrap) flowNext(6 * gUi); else ImGui::SameLine();
    ImGui::BeginDisabled(!rxing);
    if (ImGui::Button("Stop")) a.engine.hfdig().sstvManualStop();
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("End the picture and keep it.");
    if (wrap) flowEnd();
    const char* cur = S.modeSel < 0 ? "Auto" : dect2::sstvModeInfo(S.modeSel).name;
    ImGui::SetNextItemWidth(150 * gUi);
    if (ImGui::BeginCombo("Mode", cur)) {
        if (ImGui::Selectable("Auto", S.modeSel < 0)) { S.modeSel = -1; a.engine.hfdig().sstvRedecode(-1, 0, 0); S.slant = S.shift = 0; }
        for (int i = 0; i < dect2::sstvModeCount(); i++)
            if (ImGui::Selectable(dect2::sstvModeInfo(i).name, S.modeSel == i)) { S.modeSel = i; a.engine.hfdig().sstvRedecode(i, 0, 0); S.slant = S.shift = 0; }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Auto follows the VIS header. Picking a mode decodes the current picture again in that mode.");
    if (t.image && t.image->id != S.adjId && !(t.image->supersedes && t.image->supersedes == S.adjId)) { S.adjId = t.image->id; S.slant = S.shift = 0; }
    else if (t.image) S.adjId = t.image->id;
    ImGui::BeginDisabled(!t.adjustable);
    ImGui::TextUnformatted("Adjust"); ImGui::SameLine();
    ImGui::SetNextItemWidth(90 * gUi);
    bool ch = ImGui::SliderFloat("##sl", &S.slant, -5000.f, 5000.f, "slant %.0f");
    ImGui::SetNextItemWidth(90 * gUi);
    ch |= ImGui::SliderFloat("##sh", &S.shift, -80.f, 80.f, "shift %.0f px");
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Straighten the last picture: slant in ppm, shift in pixels. It is cut again from the stored audio.");
    if (ch && t.adjustable) a.engine.hfdig().sstvRedecode(t.modeIndex, S.slant, S.shift);
}

void side(App& a, const dect2::HfdigSstvTelemetry& tel, float width, bool wrap) {
    manualControls(a, tel, wrap);
    const dect2::HfdigSstvImage* cur = nullptr;
    if (S.sel >= 0 && S.sel < (int)S.items.size()) cur = S.items[(size_t)S.sel].im.get();
    const bool canSave = cur != nullptr;
    ImGui::BeginDisabled(!canSave);
    if (ImGui::Button("Save PNG") && cur) savePng(*cur);
    ImGui::EndDisabled();
    if (!canSave && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Click a picture below, then save it. Finished pictures are saved\nby themselves when \"Save every picture\" is on.");
    if (wrap) flowNext(8 * gUi); else ImGui::SameLine();
    if (ImGui::Button("Clear")) {
        a.engine.hfdig().clearResults(2);   // the pictures the receiver keeps (also in the results file)
        for (Item& it : S.items) dropItem(it);
        S.items.clear(); S.sel = -1;
        S.hideId = ~0ull;                               // set below from the telemetry shown
        S.msg.clear();
    }
    if (wrap) flowNext(12 * gUi);
    if (ImGui::Checkbox("Save every picture", &S.autoSave)) plat::prefs().setB("hfdigSstvAutoSave", S.autoSave);
    if (wrap) flowNext(12 * gUi); else ImGui::SameLine();
    if (ImGui::Checkbox("Reduce noise", &S.noise)) plat::prefs().setB("hfdigSstvNoiseFilter", S.noise);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Smooths the grain of a weak or noisy signal and keeps the edges.\nOff: the picture exactly as the decoder measured it.");
    a.engine.hfdig().setSstvNoiseFilter(S.noise);   // every frame: a cheap flag, so the saved choice is in force from the first picture
    if (wrap) flowEnd();
    if (!S.msg.empty()) { ImGui::PushTextWrapPos(0); ImGui::TextDisabled("%s", S.msg.c_str()); ImGui::PopTextWrapPos(); }
    ImGui::Spacing();
    ImGui::TextDisabled("Last pictures");
    if (S.sel >= 0) { if (wrap) flowNext(10 * gUi); else ImGui::SameLine(); if (ImGui::SmallButton("Live")) S.sel = -1; }
    if (S.items.empty()) { ImGui::TextDisabled("none yet"); return; }
    const float th = 84 * gUi, gap = 6 * gUi;
    const int perRow = std::max(1, (int)((width + gap) / (th + gap)));
    int col = 0;
    for (size_t i = 0; i < S.items.size(); i++) {
        const Item& it = S.items[i];
        if (!it.tex || !it.im) continue;
        if (col > 0) { if (wrap) flowNext(gap); else if (col < perRow) ImGui::SameLine(0, gap); else col = 0; }
        const float z = std::min(th / (float)it.im->width, th / (float)it.im->height);
        const ImVec2 sz(it.im->width * z, it.im->height * z);
        ImGui::PushID((int)i);
        ImGui::BeginGroup();
        const ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::SetNextItemAllowOverlap();   // the save icon sits on top of it
        if (ImGui::InvisibleButton("##th", ImVec2(th, th))) S.sel = (int)i;
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(p, ImVec2(p.x + th, p.y + th), IM_COL32(18, 19, 21, 255));
        dl->AddImage(it.tex->texture(), ImVec2(p.x + (th - sz.x) * 0.5f, p.y + (th - sz.y) * 0.5f), ImVec2(p.x + (th + sz.x) * 0.5f, p.y + (th + sz.y) * 0.5f));
        if (S.sel == (int)i) dl->AddRect(p, ImVec2(p.x + th, p.y + th), IM_COL32(80, 160, 255, 255), 0, 0, 2.f);
        else if (ImGui::IsItemHovered()) dl->AddRect(p, ImVec2(p.x + th, p.y + th), IM_COL32(150, 154, 158, 255));
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s, %d lines", it.im->mode.c_str(), it.im->lines);
        {
            const ImVec2 after = ImGui::GetCursorScreenPos();
            const float ih = ImGui::GetFrameHeight();
            ImGui::SetCursorScreenPos(ImVec2(p.x + th - ih - 2 * gUi, p.y + 2 * gUi));
            const std::string saveTip = picsave::tooltipText(picui::folder(), "SSTV");   // what and where
            if (iconFlat(Ic::Save, saveTip.c_str())) savePngAs(*it.im);
            ImGui::SetCursorScreenPos(after);
            ImGui::Dummy(ImVec2(0, 0));   // an item at the restored position (ImGui wants one after a cursor move)
        }
        ImGui::EndGroup();
        ImGui::PopID();
        col++;
    }
    if (wrap) flowEnd();
    picui::statusLine();
}

} // namespace

void hfdigSetDemod(const App& a, int d);   // hfdig_ui.cpp

// where SSTV is usually heard: lower sideband on 80 and 40 m, upper sideband above, FM on 2 m and from the ISS
struct SstvBand { const char* name; double mhz; int demod; const char* note; };
const SstvBand kSstvBands[] = {{"80m", 3.730, dect2::HfDemodLsb, "Europe (3.845 in America)"}, {"40m", 7.171, dect2::HfDemodLsb, ""},
                               {"20m", 14.230, dect2::HfDemodUsb, "the busiest"}, {"15m", 21.340, dect2::HfDemodUsb, ""},
                               {"10m", 28.680, dect2::HfDemodUsb, ""}, {"11m / CB band", 27.700, dect2::HfDemodUsb, "CB band: check your licence"}, {"2m", 145.500, dect2::HfDemodNfm, "FM calling frequency (Europe)"},
                               {"ISS", 145.800, dect2::HfDemodNfm, "the ISS's SSTV events, FM"},
                               {"ISS 437.550 MHz (UHF)", 437.550, dect2::HfDemodNfm, "the ISS on UHF, FM; follows the Doppler shift of about +-10 kHz with Follow the next pass"}};

void sstvBandButtons(App& a) {
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("Band"); flowNext(6 * gUi);
    for (int i = 0; i < IM_ARRAYSIZE(kSstvBands); i++) {
        const SstvBand& b = kSstvBands[i];
        const bool here = std::fabs(a.freqMhz - b.mhz) < 0.002;
        if (here) ImGui::PushStyleColor(ImGuiCol_Button, pal::accent(0.45f));
        ImGui::PushID(i);
        if (ImGui::SmallButton(b.name)) { hfdigSetDemod(a, b.demod); tuneFreq(a, b.mhz); }
        ImGui::PopID();
        if (here) ImGui::PopStyleColor();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("SSTV on %s: %.3f MHz, %s%s%s", b.name, b.mhz, dect2::hfDemodName(b.demod), b.note[0] ? "; " : "", b.note);
        flowNext(4 * gUi);
    }
    flowEnd();
}

void hfdigSstvTab(App& a, const dect2::HfdigTelemetry& t) {
    const dect2::HfdigSstvTelemetry& s = t.sstv;
    update(s);
    const bool run = a.engine.running();
    if (S.hideId == ~0ull) S.hideId = s.image ? s.image->id : 0;      // Clear: the live picture stays hidden until the next one starts
    sstvBandButtons(a);
    lamp("SSTV", !run ? 0 : (s.state == 1 ? 1 : 2));
    flowNext(10 * gUi);
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", !run ? "stopped" : s.state == 1 ? "receiving" : s.state == 2 ? "picture done, waiting for the next" : "waiting for a picture");
    flowEnd();
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    if (avail.x < 60 * gUi || avail.y < 60 * gUi) return;
    const float sideW = 200 * gUi;
    const bool wide = avail.x > 560 * gUi;
    if (wide) {
        const float picW = avail.x - sideW - 10 * gUi;
        ImGui::BeginChild("##sstvpic", ImVec2(picW, avail.y), false, ImGuiWindowFlags_NoScrollbar);
        picture(s, run, ImVec2(picW, avail.y));
        ImGui::EndChild();
        ImGui::SameLine(0, 10 * gUi);
        ImGui::BeginChild("##sstvside", ImVec2(sideW, avail.y), false);
        side(a, s, sideW, false);
        ImGui::EndChild();
    } else {
        ImGui::BeginChild("##sstvpic", ImVec2(avail.x, std::max(160 * gUi, avail.y * 0.62f)), false, ImGuiWindowFlags_NoScrollbar);
        picture(s, run, ImGui::GetContentRegionAvail());
        ImGui::EndChild();
        ImGui::BeginChild("##sstvside", ImVec2(avail.x, 0), false);
        side(a, s, avail.x, true);
        ImGui::EndChild();
    }
}
