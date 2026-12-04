// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// MMSSTV template (.mtm) reader. Layout of the file, as read from MMSSTV's Draw.cpp (LGPL; credit in tools/credits_data.tsv):
//   group:  int cmd=1 (CM_GROUP), item header, [ver>=1: int transX, transY, transColour], [ver>=2: int sizeX, sizeY], int count, items
//   item:   int cmd, item header, then the item's own fields
//   item header (all items): int ver, x1, y1, x2, y2, colour(BGR), penStyle, then int w; if (w & 0xffff0000) == 0x55aa0000 it is a tag and
//           int boxStyle, int lineWidth follow, otherwise w is the line width
//   cmd: 1 group, 2 line, 3 box, 4 text, 5 picture, 6 box-s, 7 title, 8 OLE, 9 library item
//   text:   int grade, shadow, [v1 zero], [v2 rot, x, y], [v4 rightAdj], [v5 stack, stackPara, perspective, (perspective != 0: 10 doubles)],
//           [v6 vert, vertH], string text, 4 colours, shadow colour, [v3 border colour], string fontName, int charset, height, style, dummy,
//           (grade == 3: bitmap)
//   title:  [ver>=1: int type, [v2 colVert], 4 colours, [v3 and type 4: string sound], (type 3: bitmap)]
//   picture:[ver>=1: int type, [v2 shape], [v4 adjust], [v5 transPoint], (type != 0: bitmap), (shape 5: polygon)]
//   bitmap: int w, int h, (w and h != 0: a BMP file)    string: int length, bytes
#include "dect2/ham/ham_sstv_mmsstv.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>

namespace dect2::ham::sstved {
namespace {

enum { CM_GROUP = 1, CM_LINE = 2, CM_BOX = 3, CM_TEXT = 4, CM_PIC = 5, CM_BOXS = 6, CM_TITLE = 7, CM_OLE = 8, CM_LIB = 9 };

struct Rd {
    const uint8_t* d; size_t n, p = 0; bool bad = false;
    int32_t i32() {
        if (bad || n - p < 4) { bad = true; return 0; }
        uint32_t v = d[p] | (d[p + 1] << 8) | (d[p + 2] << 16) | ((uint32_t)d[p + 3] << 24);
        p += 4; return (int32_t)v;
    }
    void skip(size_t k) { if (bad || n - p < k) bad = true; else p += k; }
    std::string str(size_t maxLen = 4096) {
        int32_t len = i32();
        if (bad || len < 0 || (size_t)len > maxLen || n - p < (size_t)len) { bad = true; return {}; }
        std::string s((const char*)d + p, (size_t)len); p += (size_t)len; return s;
    }
    // int w, int h, then a BMP file when both are non-zero; bytes of the BMP out (empty when none)
    bool bitmap(std::vector<uint8_t>& bmp) {
        int32_t w = i32(), h = i32();
        bmp.clear();
        if (bad) return false;
        if (!w || !h) return true;
        if (n - p < 14 || d[p] != 'B' || d[p + 1] != 'M') { bad = true; return false; }
        uint32_t sz = d[p + 2] | (d[p + 3] << 8) | (d[p + 4] << 16) | ((uint32_t)d[p + 5] << 24);
        if (sz < 54 || sz > (16u << 20) || n - p < sz) { bad = true; return false; }
        bmp.assign(d + p, d + p + sz); p += sz; return true;
    }
};

struct Head { int32_t cmd = 0, ver = 0, x1 = 0, y1 = 0, x2 = 0, y2 = 0, lineColor = 0, lineStyle = 0, lineWidth = 0, boxStyle = 0; };

bool readHead(Rd& r, Head& h) {
    h.ver = r.i32(); h.x1 = r.i32(); h.y1 = r.i32(); h.x2 = r.i32(); h.y2 = r.i32();
    h.lineColor = r.i32(); h.lineStyle = r.i32();
    int32_t w = r.i32();
    if (((uint32_t)w & 0xffff0000u) == 0x55aa0000u) { h.boxStyle = r.i32(); h.lineWidth = r.i32(); }
    else { h.boxStyle = 0; h.lineWidth = w; }
    auto cl = [](int32_t& v) { v = std::max(-100000, std::min(100000, v)); };   // wild values cannot overflow later arithmetic
    cl(h.x1); cl(h.y1); cl(h.x2); cl(h.y2); cl(h.lineWidth);
    return !r.bad;
}

uint32_t rgb(int32_t bgr) { return ((uint32_t)bgr & 0xff) << 16 | ((uint32_t)bgr & 0xff00) | (((uint32_t)bgr >> 16) & 0xff); }

std::string toUtf8(const std::string& s, bool latin1) {
    std::string o;
    for (unsigned char c : s) {
        if (c < 0x80) o += (char)c;
        else if (latin1) { o += (char)(0xC0 | (c >> 6)); o += (char)(0x80 | (c & 0x3F)); }
        else o += '?';
    }
    return o;
}

std::string expandMacros(const std::string& t, const MmsstvMacros& m) {
    std::string o;
    for (size_t i = 0; i < t.size(); i++) {
        if (t[i] != '%' || i + 1 >= t.size()) { o += t[i]; continue; }
        const char c = t[++i];
        std::string v; bool have = true;
        switch (c) {
            case 'm': v = m.myCall; break;
            case 'c': v = m.toCall; break;
            case 'C': v = m.toCall; for (auto& ch : v) ch = (char)std::tolower((unsigned char)ch); break;
            case 'n': v = m.name; break;
            case 'q': v = m.qth; break;
            case 'r': v = m.rstSent; break;
            case 's': v = m.rstMine; break;
            case 'R': v = m.rstSent.substr(0, 3); break;
            case 'N': v = m.rstSent.size() > 3 ? m.rstSent.substr(3) : ""; break;
            case 'v': v = m.version; break;
            case '%': o += '%'; continue;
            default: have = false;
        }
        if (have && !v.empty()) o += v;
        else { o += '%'; o += c; }
    }
    return o;
}

}  // namespace

MmsstvImport importMmsstvTemplate(const uint8_t* data, size_t size, int w, int h, const MmsstvMacros& mac) {
    MmsstvImport out;
    out.layout.header.enabled = false;
    auto note = [&](const std::string& s) { if (out.notes.size() < 200) out.notes.push_back(s); };
    if (!data || w <= 0 || h <= 0) { note("no data"); return out; }
    Rd r{data, size};
    if (r.i32() != CM_GROUP) { note("not an MMSSTV template (no group marker)"); return out; }
    Head g;
    if (!readHead(r, g)) { note("template header cut off"); return out; }
    if (g.ver < 0 || g.ver > 100) { note("template version out of range"); return out; }
    if (g.ver >= 1) { r.i32(); r.i32(); r.i32(); }
    int sx = 320, sy = 256;
    if (g.ver >= 2) { sx = r.i32(); sy = r.i32(); }
    int32_t cnt = r.i32();
    if (r.bad) { note("template header cut off"); return out; }
    if (sx < 16 || sx > 4096 || sy < 16 || sy > 4096) { sx = 320; sy = 256; }
    if (cnt < 0 || cnt > 4096) { note("item count out of range"); return out; }
    out.ok = true; out.srcW = sx; out.srcH = sy;
    const double fx = (double)w / sx, fy = (double)h / sy;
    auto X = [&](int v) { return (int)std::lround(v * fx); };
    auto Y = [&](int v) { return (int)std::lround(v * fy); };

    for (int idx = 0; idx < cnt; idx++) {
        int32_t cmd = r.i32();
        Head it;
        if (r.bad) { note("file ends before item " + std::to_string(idx + 1) + " of " + std::to_string(cnt)); break; }
        if (cmd < CM_LINE || cmd > CM_LIB) { note("unknown item type " + std::to_string(cmd) + ", rest of the file not read"); break; }
        if (!readHead(r, it) || it.ver < 0 || it.ver > 100) { note("item " + std::to_string(idx + 1) + " cut off"); break; }
        const int x1 = std::min(it.x1, it.x2), x2 = std::max(it.x1, it.x2), y1 = std::min(it.y1, it.y2), y2 = std::max(it.y1, it.y2);
        if (cmd == CM_LINE) { note("line skipped (no line layer in the editor)"); continue; }
        if (cmd == CM_BOX || cmd == CM_BOXS) {
            Layer l; l.kind = Layer::Image; l.x = X(x1); l.y = Y(y1); l.w = std::max(1, X(x2 - x1)); l.h = std::max(1, Y(y2 - y1));
            l.borderW = std::max(1, std::min(100, X(it.lineWidth))); l.borderColor = rgb(it.lineColor);
            out.layout.layers.push_back(l);
            note("box imported as a border-only picture layer (fill and line style not kept)");
            continue;
        }
        if (cmd == CM_TITLE) {
            int32_t type = 1, vert = 0, c[4] = {0, 0, 0, 0};
            if (it.ver >= 1) {
                type = r.i32();
                if (it.ver >= 2) vert = r.i32();
                for (auto& v : c) v = r.i32();
                if (it.ver >= 3 && type == 4) r.str();
                if (type == 3) { std::vector<uint8_t> b; r.bitmap(b); }
            }
            if (r.bad) { note("title bar cut off"); break; }
            if (y2 < 20 * sy / 256 + 4 && !out.layout.header.enabled) {
                Header& hd = out.layout.header;
                hd.enabled = true; hd.height = std::max(4, Y(y2 - y1 + 1)); hd.vertical = vert != 0;
                hd.color1 = rgb(c[0]); hd.color2 = (type == 0) ? hd.color1 : (type == 2 ? rgb(c[3]) : rgb(c[1]));
                hd.sizePx = std::max(8, hd.height - 6); hd.text.clear();
                if (type >= 3) note("title bar of type " + std::to_string(type) + " approximated as a two-colour bar");
                if (type == 2) note("four-colour title bar approximated as first to last colour");
            } else note("title bar not at the top skipped (the editor has a top header only)");
            continue;
        }
        if (cmd == CM_TEXT) {
            int32_t grade = r.i32(), shadow = r.i32(), zero = 0, rot = 0, tx = it.x1, ty = it.y1, stack = 0, vert = 0;
            if (it.ver >= 1) zero = r.i32();
            if (it.ver >= 2) { rot = r.i32(); tx = r.i32(); ty = r.i32(); }
            rot = std::max(-360, std::min(360, rot)); tx = std::max(-100000, std::min(100000, tx)); ty = std::max(-100000, std::min(100000, ty));
            if (it.ver >= 4) r.i32();
            if (it.ver >= 5) { stack = r.i32(); r.i32(); int32_t ps = r.i32(); if (ps) r.skip(80); }
            if (it.ver >= 6) { vert = r.i32(); r.i32(); }
            std::string text = r.str();
            int32_t c[4]; for (auto& v : c) v = r.i32();
            int32_t cs = r.i32(), cb = 0;
            if (it.ver >= 3) cb = r.i32();
            (void)cb;
            std::string font = r.str(256);
            int32_t charset = r.i32(), height = r.i32(); r.i32(); r.i32();
            if (grade == 3) { std::vector<uint8_t> b; r.bitmap(b); }
            if (r.bad) { note("text item cut off"); break; }
            Layer l; l.kind = Layer::Text;
            l.text = expandMacros(toUtf8(text, (charset & 0xff) != 128), mac);
            l.x = X(x1); l.y = Y(y1);
            if (rot) { l.x = X(tx); l.y = Y(ty); }
            const double em = std::min(1000.0, height < 0 ? -(double)height : (double)height * 96.0 / 72.0);
            l.sizePx = std::max(6, std::min(400, (int)std::lround(em * fy)));
            l.color = rgb(c[0]);
            if (grade == 1) { l.gradient = true; l.gradientVertical = false; l.color2 = rgb(c[3]); }
            else if (grade == 2) { l.gradient = true; l.gradientVertical = true; l.color2 = rgb(c[1]); }
            else if (grade == 3) note("bitmap text fill replaced by the first colour");
            else if (grade != 0) note("text fill type " + std::to_string(grade) + " unknown, first colour used");
            if (shadow) { l.shadow = true; l.shadowColor = rgb(cs); l.shadowDx = l.shadowDy = (shadow == 1) ? 1 : 2; }
            if (shadow > 7 || shadow < 0) note("text shadow type " + std::to_string(shadow) + " unknown");
            l.rotation = -(double)rot;   // MMSSTV turns counter-clockwise
            l.vertical = stack != 0 || vert != 0;
            l.slashedZero = zero != 0;
            if (!font.empty()) { /* font names are not kept: the editor picks its own font */ }
            out.layout.layers.push_back(l);
            continue;
        }
        if (cmd == CM_PIC) {
            int32_t type = 0, shape = 0;
            std::vector<uint8_t> bmp;
            if (it.ver >= 1) {
                type = r.i32();
                if (it.ver >= 2) shape = r.i32();
                if (it.ver >= 4) r.i32();
                if (it.ver >= 5) r.i32();
                if (type) r.bitmap(bmp);
                if (shape == 5) {
                    int32_t n = r.i32();
                    if (n == 0x55aa2233) { n = r.i32(); r.i32(); r.i32(); }
                    if (n < 0 || n > (1 << 20)) r.bad = true; else r.skip((size_t)n * 8);
                }
            }
            if (r.bad) { note("picture item cut off"); break; }
            if (type == 0 || bmp.empty()) { note("placeholder for the live picture skipped"); continue; }
            Layer l; l.kind = Layer::Image; l.x = X(x1); l.y = Y(y1); l.w = std::max(1, X(x2 - x1)); l.h = std::max(1, Y(y2 - y1));
            if (it.lineStyle != -1 && it.lineWidth > 0) { l.borderW = std::min(100, X(it.lineWidth)); l.borderColor = rgb(it.lineColor); }
            if (shape != 0) note("picture shape " + std::to_string(shape) + " drawn as a plain rectangle");
            out.pictures.push_back({(int)out.layout.layers.size(), std::move(bmp)});
            out.layout.layers.push_back(l);
            continue;
        }
        if (cmd == CM_LIB) {
            r.str(256); int32_t n = r.i32();
            if (n < 0 || n > (16 << 20)) r.bad = true; else r.skip((size_t)n);
            if (r.bad) { note("library item cut off"); break; }
            note("plug-in library item skipped");
            continue;
        }
        // CM_OLE: an OLE container of unknown length follows, the rest of the file cannot be found
        note("embedded OLE object found: the rest of the file is not read");
        break;
    }
    return out;
}

int writeMmsstvPictures(MmsstvImport& imp, const std::string& dir, const std::string& prefix) {
    int n = 0;
    for (const MmsstvPicture& p : imp.pictures) {
        if (p.layerIndex < 0 || (size_t)p.layerIndex >= imp.layout.layers.size()) continue;
        const std::string path = dir + "/" + prefix + std::to_string(p.layerIndex) + ".bmp";
        std::ofstream f(path, std::ios::binary);
        if (!f) continue;
        f.write((const char*)p.bmp.data(), (std::streamsize)p.bmp.size());
        if (!f) continue;
        imp.layout.layers[(size_t)p.layerIndex].path = path;
        n++;
    }
    return n;
}

}  // namespace dect2::ham::sstved
