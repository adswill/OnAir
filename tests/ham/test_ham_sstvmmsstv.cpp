// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// MMSSTV template (.mtm) import: a template byte stream built by hand in the documented format (group, title bar, text with gradient and
// shadow and a macro, a picture with an embedded BMP, a box, a line), then truncated and random input that must never crash.
#include "dect2/ham/ham_sstv_mmsstv.h"
#include "../common/test_util.h"
#include <cstring>
#include <random>
#define CK(c) CHECK(c, "%s", #c)
using namespace dect2::ham::sstved;
typedef std::vector<uint8_t> Bytes;

static void i32(Bytes& b, int32_t v) { for (int i = 0; i < 4; i++) b.push_back((uint8_t)((uint32_t)v >> (8 * i))); }
static void str(Bytes& b, const std::string& s) { i32(b, (int32_t)s.size()); b.insert(b.end(), s.begin(), s.end()); }
static void head(Bytes& b, int ver, int x1, int y1, int x2, int y2, int32_t col, int32_t lw) {
    i32(b, ver); i32(b, x1); i32(b, y1); i32(b, x2); i32(b, y2); i32(b, col); i32(b, 0); i32(b, lw);
}
static Bytes bmp2x2() {   // a 2x2 24 bit BMP file (70 bytes)
    Bytes b = {'B', 'M'}; i32(b, 70); i32(b, 0); i32(b, 54);
    i32(b, 40); i32(b, 2); i32(b, 2); b.push_back(1); b.push_back(0); b.push_back(24); b.push_back(0);
    for (int i = 0; i < 6; i++) i32(b, 0);
    while (b.size() < 70) b.push_back(0x80);
    return b;
}
static Bytes sample() {
    Bytes b;
    i32(b, 1);                                   // CM_GROUP
    head(b, 2, 0, 0, 0, 0, 0, 0); i32(b, 0); i32(b, 0); i32(b, 0); i32(b, 320); i32(b, 256);
    i32(b, 6);                                   // six items
    i32(b, 7); head(b, 3, 0, 0, 319, 15, 0, 0);  // title bar: type 1, vertical 0, 0xBBGGRR red -> blue
    i32(b, 1); i32(b, 0); i32(b, 0x0000FF); i32(b, 0xFF0000); i32(b, 0); i32(b, 0);
    i32(b, 4); head(b, 7, 20, 100, 200, 140, 0, 3);  // text v7
    i32(b, 1); i32(b, 1); i32(b, 1); i32(b, 30); i32(b, 20); i32(b, 100);   // grade 1, shadow 1, zero, rot 30, x, y
    i32(b, 0); i32(b, 0); i32(b, 0); i32(b, 0); i32(b, 0); i32(b, 0);       // rightAdj, stack, stackPara, perspective, vert, vertH
    str(b, "DE %m to %c 100");
    i32(b, 0x0000FF); i32(b, 0x00FF00); i32(b, 0xFF0000); i32(b, 0x00FFFF); i32(b, 0x808080); i32(b, 0);   // 4 colours, shadow, border
    str(b, "Arial"); i32(b, 0); i32(b, -40); i32(b, 0); i32(b, 0);
    i32(b, 5); head(b, 5, 10, 20, 110, 70, 0x00FF00, 2);   // picture type 1 with a bitmap
    i32(b, 1); i32(b, 0); i32(b, 0); i32(b, 0);
    i32(b, 2); i32(b, 2); { Bytes m = bmp2x2(); b.insert(b.end(), m.begin(), m.end()); }
    i32(b, 3); head(b, 0, 5, 5, 105, 55, 0x0000FF, 2);     // box
    i32(b, 2); head(b, 0, 0, 0, 50, 50, 0, 1);             // line
    return b;
}

int main() {
    const Bytes f = sample();
    MmsstvMacros m; m.myCall = "LY1ABC"; m.toCall = "DL1XYZ";
    MmsstvImport r = importMmsstvTemplate(f.data(), f.size(), 320, 256, m);
    CK(r.ok);
    CK(r.srcW == 320 && r.srcH == 256);
    CK(r.layout.header.enabled && r.layout.header.height == 16);
    CK(r.layout.header.color1 == 0xFF0000 && r.layout.header.color2 == 0x0000FF);   // BGR file colours to 0xRRGGBB
    CK(r.layout.layers.size() == 3);                                                // text, picture, box (line skipped)
    if (r.layout.layers.size() == 3) {
        const Layer& t = r.layout.layers[0];
        CK(t.kind == Layer::Text && t.text == "DE LY1ABC to DL1XYZ 100");
        CK(t.x == 20 && t.y == 100 && t.sizePx == 40);
        CK(t.color == 0xFF0000 && t.gradient && !t.gradientVertical && t.color2 == 0xFFFF00);
        CK(t.shadow && t.shadowColor == 0x808080 && t.slashedZero && t.rotation == -30.0 && !t.vertical);
        const Layer& p = r.layout.layers[1];
        CK(p.kind == Layer::Image && p.x == 10 && p.y == 20 && p.w == 100 && p.h == 50 && p.borderW == 2 && p.borderColor == 0x00FF00 && p.path.empty());
        CK(r.layout.layers[2].kind == Layer::Image && r.layout.layers[2].borderColor == 0xFF0000);
    }
    CK(r.pictures.size() == 1 && r.pictures[0].layerIndex == 1 && r.pictures[0].bmp.size() == 70 && r.pictures[0].bmp[0] == 'B');
    CK(!r.notes.empty());

    MmsstvImport s = importMmsstvTemplate(f.data(), f.size(), 640, 512);       // scaled to twice the size; unset macros stay visible
    CK(s.ok && s.layout.layers.size() == 3 && s.layout.layers[0].x == 40 && s.layout.layers[0].sizePx == 80 && s.layout.header.height == 32);
    CK(s.layout.layers[0].text == "DE %m to %c 100");

    // every cut-off point and every flipped byte: no crash, and nothing read beyond the data
    size_t okCount = 0;
    for (size_t n = 0; n <= f.size(); n++) { MmsstvImport t = importMmsstvTemplate(f.data(), n, 320, 256); okCount += t.ok; }
    CK(okCount > 0);
    for (size_t i = 0; i < f.size(); i++) for (int bit : {0, 7, 30}) {
        Bytes g = f; g[i] ^= (uint8_t)(1 << (bit & 7)); if (bit == 30) g[i] = 0xFF;
        MmsstvImport t = importMmsstvTemplate(g.data(), g.size(), 320, 256);
        CK(t.layout.layers.size() <= 4096);
    }
    std::mt19937 rng(12345);
    for (int k = 0; k < 3000; k++) {
        Bytes g((size_t)(rng() % 300));
        for (auto& c : g) c = (uint8_t)rng();
        if (g.size() >= 4 && (k & 1)) { g[0] = 1; g[1] = g[2] = g[3] = 0; }
        importMmsstvTemplate(g.data(), g.size(), 320, 256);
    }
    CK(!importMmsstvTemplate(nullptr, 0, 320, 256).ok);
    CK(!importMmsstvTemplate(f.data(), 0, 320, 256).ok);
    return testSummary("ham_sstvmmsstv");
}
