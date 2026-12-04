// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The SSTV picture editor in the transmit panel (under "What to send" of the SSTV mode): a preview of the picture, a layer list, a header
// bar, text and image layers, quick texts and named layouts. The picture is drawn by core/src/ham/ham_sstv_editor.cpp; with "Send the
// editor picture" ticked it is written to a PPM in the data folder and that file becomes the picture the transmitter sends.
#include "../ui/kit/kit.h"
#include "../app.h"
#include "../i18n/i18n.h"
#include "../platform/platform.h"
#include "tx_state.h"
#include "dect2/ham/ham_sstv_editor.h"
#include "dect2/ham/ham_sstv_mmsstv.h"
#include "dect2/hfdig/hfdig_sstv.h"
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace txui {
namespace {

namespace ed = dect2::ham::sstved;
namespace fs = std::filesystem;

// The interface's own TrueType font for the default text (as the video generator's overlay does).
std::shared_ptr<const std::vector<uint8_t>> atlasFont() {
    const ImFontAtlas* at = ImGui::GetIO().Fonts;
    const ImFontConfig* best = nullptr;
    for (const ImFontConfig& c : at->Sources)
        if (!c.MergeMode && c.FontData && c.FontDataSize > 1000 && (!best || c.FontDataSize > best->FontDataSize)) best = &c;
    if (!best) return nullptr;
    const uint8_t* d = (const uint8_t*)best->FontData;
    return std::make_shared<std::vector<uint8_t>>(d, d + best->FontDataSize);
}

struct Editor {
    ed::Layout lay;
    ed::Renderer rend;
    bool inited = false, dirty = true, send = false, focus = false;
    int sel = -1;                         // index into lay.layers, -1 none
    gfx::Image* img = nullptr;
    int iw = 0, ih = 0;
    std::string toCall, rst = "595", layName;
    std::string outPath;
    std::vector<std::string> names;
    int nameSel = -1;
    bool namesLoaded = false;
    std::string importErr;                // one line, empty when the last import worked
    std::vector<std::string> importNotes;
};

Editor& E() { static Editor e; return e; }

std::string layoutDir() { return plat::dataDir() + "/sstv_layouts"; }

std::string readFile(const std::string& p) {
    std::ifstream f(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}
bool writeFile(const std::string& p, const std::string& d) {
    std::ofstream f(p, std::ios::binary);
    if (!f) return false;
    f.write(d.data(), (std::streamsize)d.size());
    return (bool)f;
}

void refreshNames(Editor& e) {
    e.names.clear();
    std::error_code ec;
    for (const auto& de : fs::directory_iterator(layoutDir(), ec)) {
        const std::string n = de.path().stem().string();
        if (de.path().extension() == ".json" && n != "_current") e.names.push_back(n);
    }
    std::sort(e.names.begin(), e.names.end());
    e.namesLoaded = true;
}

ImU32 toIm(uint32_t c) { return 0xFF000000u | ((c & 255u) << 16) | (c & 0xFF00u) | ((c >> 16) & 255u); }   // picture pixel 0xRRGGBB to ImGui ABGR, not a UI colour

bool colorEdit(const char* label, uint32_t& c) {
    float f[3] = {((c >> 16) & 255) / 255.f, ((c >> 8) & 255) / 255.f, (c & 255) / 255.f};
    if (!ImGui::ColorEdit3(label, f, ImGuiColorEditFlags_NoInputs)) return false;
    auto b = [](float v) { return (uint32_t)(std::clamp(v, 0.f, 1.f) * 255.f + 0.5f); };
    c = (b(f[0]) << 16) | (b(f[1]) << 8) | b(f[2]);
    return true;
}

bool textRow(const char* label, std::string& s, float w = 220) {
    char buf[512];
    snprintf(buf, sizeof buf, "%s", s.c_str());
    ImGui::SetNextItemWidth(w);
    if (!ImGui::InputText(label, buf, sizeof buf)) return false;
    s = buf;
    return true;
}

bool fileRow(const char* id, std::string& path) {
    bool ch = textRow(id, path, 200);
    ImGui::SameLine();
    const std::string b = std::string(tr("Browse")) + std::string("##b") + id;
    if (ImGui::SmallButton(b.c_str())) {
        const std::string p = plat::openFileDialog();
        if (!p.empty()) { path = p; ch = true; }
    }
    return ch;
}

std::string baseName(const std::string& p) {
    const auto k = p.find_last_of("/\\");
    return k == std::string::npos ? p : p.substr(k + 1);
}

void addText(Editor& e, const std::string& t, int w, int h) {
    ed::Layer l;
    l.kind = ed::Layer::Text;
    l.text = t;
    l.sizePx = std::max(12, h / 8);
    l.x = w / 8;
    l.y = h / 2 - l.sizePx / 2;
    e.lay.layers.push_back(l);
    e.sel = (int)e.lay.layers.size() - 1;
    e.dirty = true;
}

void moveLayer(Editor& e, int dx, int dy) {
    if (e.sel < 0 || e.sel >= (int)e.lay.layers.size()) return;
    e.lay.layers[(size_t)e.sel].x += dx;
    e.lay.layers[(size_t)e.sel].y += dy;
    e.dirty = true;
}

void preview(Editor& e, int W, int H) {
    const float availW = std::min(ImGui::GetContentRegionAvail().x, 420.f);
    const float sc = availW / (float)W;
    const ImVec2 size(W * sc, H * sc);
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##sstvcanvas", size);
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (e.img) dl->AddImage(e.img->texture(), p0, ImVec2(p0.x + size.x, p0.y + size.y));
    if (ImGui::IsItemActivated()) {
        e.focus = true;
        const ImVec2 m = ImGui::GetIO().MousePos;
        const int px = (int)((m.x - p0.x) / sc), py = (int)((m.y - p0.y) / sc);
        int hit = -1;
        for (int i = (int)e.lay.layers.size() - 1; i >= 0; i--) {
            const ed::Box b = e.rend.bounds(e.lay.layers[(size_t)i]);
            if (px >= b.x0 && px < b.x1 && py >= b.y0 && py < b.y1) { hit = i; break; }
        }
        e.sel = hit;
    } else if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !hovered) {
        e.focus = false;
    }
    if (ImGui::IsItemActive() && e.sel >= 0 && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.f)) {
        static float ax = 0, ay = 0;   // sub-pixel remainder of the drag
        const ImVec2 d = ImGui::GetIO().MouseDelta;
        ax += d.x / sc; ay += d.y / sc;
        const int dx = (int)ax, dy = (int)ay;
        ax -= (float)dx; ay -= (float)dy;
        if (dx || dy) moveLayer(e, dx, dy);
    }
    if ((hovered || e.focus) && !ImGui::GetIO().WantTextInput) {
        const int st = ImGui::GetIO().KeyShift ? 10 : 1;
        if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) moveLayer(e, -st, 0);
        if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) moveLayer(e, st, 0);
        if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) moveLayer(e, 0, -st);
        if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) moveLayer(e, 0, st);
    }
    if (e.sel >= 0 && e.sel < (int)e.lay.layers.size()) {
        const ed::Box b = e.rend.bounds(e.lay.layers[(size_t)e.sel]);
        dl->AddRect(ImVec2(p0.x + b.x0 * sc, p0.y + b.y0 * sc), ImVec2(p0.x + b.x1 * sc, p0.y + b.y1 * sc), ImGui::GetColorU32(kit::tokens().accent), 0, 0, 1.5f);
    }
}

void textOptions(Editor& e, ed::Layer& l) {
    bool c = false;
    c |= textRow("##ltext", l.text);
    ImGui::SameLine(); ImGui::TextUnformatted(tr("Text"));
    ImGui::SetNextItemWidth(120 * gUi);
    c |= ImGui::SliderInt(tr("Size"), &l.sizePx, 8, 120);
    c |= colorEdit(tr("Colour"), l.color);
    ImGui::TextUnformatted(tr("Font file"));
    c |= fileRow("##lfont", l.fontPath);
    if (ImGui::TreeNode(trw("More"))) {
        c |= ImGui::Checkbox(tr("Shadow"), &l.shadow);
        if (l.shadow) { ImGui::SameLine(); c |= colorEdit("##shc", l.shadowColor); }
        c |= ImGui::Checkbox(tr("Gradient"), &l.gradient);
        if (l.gradient) {
            ImGui::SameLine(); c |= colorEdit("##g2", l.color2);
            ImGui::SameLine();
            int dir = l.gradientVertical ? 1 : 0;
            ImGui::SetNextItemWidth(110 * gUi);
            if (ImGui::Combo("##gdir", &dir, "Horizontal\0Vertical\0")) { l.gradientVertical = dir == 1; c = true; }
        }
        float rot = (float)l.rotation;
        ImGui::SetNextItemWidth(140 * gUi);
        if (ImGui::SliderFloat(tr("Rotation"), &rot, -180.f, 180.f, "%.0f")) { l.rotation = rot; c = true; }
        c |= ImGui::Checkbox(tr("Vertical text"), &l.vertical);
        c |= ImGui::Checkbox(tr("Slashed zero"), &l.slashedZero);
        ImGui::TreePop();
    }
    if (c) e.dirty = true;
}

void imageOptions(Editor& e, ed::Layer& l) {
    bool c = false;
    c |= fileRow("##lpath", l.path);
    ImGui::SetNextItemWidth(80 * gUi); c |= ImGui::InputInt(tr("Width"), &l.w, 0);
    ImGui::SameLine(); ImGui::SetNextItemWidth(80 * gUi); c |= ImGui::InputInt(tr("Height"), &l.h, 0);
    ImGui::SetNextItemWidth(80 * gUi); c |= ImGui::SliderInt(tr("Border"), &l.borderW, 0, 20);
    if (l.borderW > 0) { ImGui::SameLine(); c |= colorEdit("##bc", l.borderColor); }
    l.w = std::max(1, l.w); l.h = std::max(1, l.h);
    if (c) { e.rend.clearCaches(); e.dirty = true; }
}

}  // namespace

void sstvEditorPanel(TxUi& s, bool running) {
    Editor& e = E();
    const auto& info = sstvModeInfo(std::max(0, s.variant));
    const int W = info.width, H = info.height;
    if (!e.inited) {
        e.inited = true;
        e.rend.setDefaultFont(atlasFont());
        std::error_code ec;
        fs::create_directories(layoutDir(), ec);
        std::string err;
        const std::string cur = readFile(layoutDir() + "/_current.json");
        if (cur.empty() || !ed::fromJson(cur, e.lay, err)) e.lay = ed::defaultLayout(ONAIR_VERSION, s.callsign);
        e.outPath = plat::dataDir() + "/sstv_editor_out.ppm";
    }
    if (!ImGui::TreeNode(trw("Picture editor"))) return;
    ImGui::BeginDisabled(running);
    if (ImGui::Checkbox(tr("Send the editor picture"), &e.send)) {
        e.dirty = true;
        if (!e.send && e.outPath == s.file) s.file[0] = 0;
    }
    ImGui::EndDisabled();

    preview(e, W, H);

    // header bar
    ed::Header& h = e.lay.header;
    bool c = false;
    c |= ImGui::Checkbox(tr("Header bar"), &h.enabled);
    if (h.enabled) { ImGui::SameLine(); c |= textRow("##htext", h.text, 200); }
    // layers
    ImGui::TextUnformatted(tr("Layers"));
    for (int i = (int)e.lay.layers.size() - 1; i >= 0; i--) {
        const ed::Layer& l = e.lay.layers[(size_t)i];
        std::string lab = (l.kind == ed::Layer::Text ? l.text : baseName(l.path));
        if (lab.empty()) lab = tr("(empty)");
        lab += "##ly" + std::to_string(i);
        if (ImGui::Selectable(lab.c_str(), e.sel == i)) e.sel = i;
    }
    const bool has = e.sel >= 0 && e.sel < (int)e.lay.layers.size();
    ImGui::BeginDisabled(!has);
    if (ImGui::SmallButton(tr("Up")) && e.sel + 1 < (int)e.lay.layers.size()) { std::swap(e.lay.layers[(size_t)e.sel], e.lay.layers[(size_t)e.sel + 1]); e.sel++; c = true; }
    ImGui::SameLine();
    if (ImGui::SmallButton(tr("Down")) && e.sel > 0) { std::swap(e.lay.layers[(size_t)e.sel], e.lay.layers[(size_t)e.sel - 1]); e.sel--; c = true; }
    ImGui::SameLine();
    if (ImGui::SmallButton(tr("Delete"))) { e.lay.layers.erase(e.lay.layers.begin() + e.sel); e.sel = -1; c = true; }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::SmallButton(tr("Add text"))) addText(e, "", W, H);
    ImGui::SameLine();
    if (ImGui::SmallButton(tr("Add image"))) {
        const std::string p = plat::openFileDialog();
        if (!p.empty()) {
            ed::Layer l;
            l.kind = ed::Layer::Image; l.path = p; l.w = W / 3; l.h = H / 3; l.x = W / 3; l.y = H / 3;
            e.lay.layers.push_back(l);
            e.sel = (int)e.lay.layers.size() - 1;
            c = true;
        }
    }
    ImGui::SameLine();
    if (ImGui::SmallButton(tr("Background"))) {
        const std::string p = plat::openFileDialog();
        if (!p.empty()) { e.lay.background = p; e.rend.clearCaches(); c = true; }
    }
    if (!e.lay.background.empty()) { ImGui::SameLine(); if (ImGui::SmallButton(tr("No background"))) { e.lay.background.clear(); c = true; } }
    // MMSSTV template import
    if (ImGui::SmallButton(tr("Import MMSSTV template (.mtm)..."))) {
        const std::string p = plat::openFileDialog();   // the dialog has no filter: the reader rejects anything that is not a template
        if (!p.empty()) {
            const std::string bytes = readFile(p);
            ed::MmsstvMacros m;
            m.myCall = s.callsign; m.toCall = e.toCall; m.rstSent = e.rst; m.version = ONAIR_VERSION;
            ed::MmsstvImport r = ed::importMmsstvTemplate((const uint8_t*)bytes.data(), bytes.size(), W, H, m);
            if (!r.ok) {
                e.importErr = std::string(tr("Could not read this file as an MMSSTV template: ")) + baseName(p);
                e.importNotes.clear();
            } else {
                const fs::path stem = fs::path(p).stem();
                std::error_code ec;
                fs::create_directories(plat::dataDir() + "/sstv_import", ec);
                ed::writeMmsstvPictures(r, plat::dataDir() + "/sstv_import", stem.string() + "_");
                e.lay = r.layout;
                e.importNotes = r.notes;
                e.importErr.clear();
                e.sel = -1;
                e.rend.clearCaches();
                c = true;
            }
        }
    }
    if (!e.importErr.empty()) ImGui::TextColored(kit::tokens().error, "%s", e.importErr.c_str());
    if (!e.importNotes.empty() && ImGui::TreeNode(trw("Import notes"))) {
        for (const std::string& n : e.importNotes) ImGui::BulletText("%s", n.c_str());
        ImGui::TreePop();
    }
    // quick texts
    ImGui::TextUnformatted(tr("Quick text"));
    if (ImGui::SmallButton("CQ SSTV")) addText(e, "CQ SSTV", W, H);
    ImGui::SameLine();
    const std::string call = s.callsign;
    ImGui::BeginDisabled(call.empty());
    if (ImGui::SmallButton(call.empty() ? tr("My callsign") : call.c_str())) addText(e, call, W, H);
    ImGui::EndDisabled();
    textRow("##tocall", e.toCall, 90);
    ImGui::SameLine();
    ImGui::BeginDisabled(e.toCall.empty());
    if (ImGui::SmallButton(tr("To"))) addText(e, e.toCall, W, H);
    ImGui::EndDisabled();
    ImGui::SameLine();
    textRow("##rst", e.rst, 50);
    ImGui::SameLine();
    if (ImGui::SmallButton("RST")) addText(e, "RST " + e.rst, W, H);
    // selected layer
    if (e.sel >= 0 && e.sel < (int)e.lay.layers.size()) {
        ed::Layer& l = e.lay.layers[(size_t)e.sel];
        ImGui::Separator();
        if (l.kind == ed::Layer::Text) textOptions(e, l); else imageOptions(e, l);
    }
    // layouts
    ImGui::Separator();
    if (!e.namesLoaded) refreshNames(e);
    ImGui::SetNextItemWidth(140 * gUi);
    if (ImGui::BeginCombo("##laylist", e.nameSel >= 0 && e.nameSel < (int)e.names.size() ? e.names[(size_t)e.nameSel].c_str() : tr("Layouts"))) {
        for (int i = 0; i < (int)e.names.size(); i++)
            if (ImGui::Selectable(e.names[(size_t)i].c_str(), e.nameSel == i)) {
                e.nameSel = i;
                ed::Layout l2; std::string err;
                if (ed::fromJson(readFile(layoutDir() + "/" + e.names[(size_t)i] + ".json"), l2, err)) { e.lay = l2; e.sel = -1; e.layName = e.names[(size_t)i]; e.rend.clearCaches(); c = true; }
            }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    textRow("##layname", e.layName, 120);
    ImGui::SameLine();
    ImGui::BeginDisabled(e.layName.empty());
    if (ImGui::SmallButton(tr("Save"))) {
        std::string n;
        for (char ch : e.layName) n += (isalnum((unsigned char)ch) || ch == '-' || ch == '_' || ch == ' ') ? ch : '_';
        if (writeFile(layoutDir() + "/" + n + ".json", ed::toJson(e.lay))) { refreshNames(e); e.nameSel = -1; }
    }
    ImGui::EndDisabled();
    if (c) e.dirty = true;

    // draw, show, write
    if (e.dirty || !e.img || e.iw != W || e.ih != H) {
        std::vector<uint8_t> rgb;
        e.rend.render(e.lay, W, H, rgb);
        if (!e.img || e.iw != W || e.ih != H) { delete e.img; e.img = gGfx->createImage(W, H, 0xFF000000u); e.iw = W; e.ih = H; }
        std::vector<uint32_t> px((size_t)W * (size_t)H);
        for (size_t i = 0; i < px.size(); i++) px[i] = 0xFF000000u | rgb[i * 3] | ((uint32_t)rgb[i * 3 + 1] << 8) | ((uint32_t)rgb[i * 3 + 2] << 16);
        e.img->update(0, 0, W, H, px.data());
        if (e.send && writeFile(e.outPath, ed::ppmBytes(W, H, rgb))) snprintf(s.file, sizeof s.file, "%s", e.outPath.c_str());
        writeFile(layoutDir() + "/_current.json", ed::toJson(e.lay));
        e.dirty = false;
    }
    ImGui::TreePop();
}

}  // namespace txui
