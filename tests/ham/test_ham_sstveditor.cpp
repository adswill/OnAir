// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// SSTV picture editor renderer: header colours, gradient text, slashed zero, rotation, a 1 px move, JSON round trip.
#include "dect2/ham/ham_sstv_editor.h"
#include "../common/test_util.h"
#include <cstdio>
#include <fstream>
#include <cstring>
#include <iterator>
#define CK(c) CHECK(c, "%s", #c)
using namespace dect2::ham::sstved;

static std::shared_ptr<const std::vector<uint8_t>> readFont() {
    for (const char* p : {"third_party/fonts/Inter-Regular.ttf", "../third_party/fonts/Inter-Regular.ttf", "../../third_party/fonts/Inter-Regular.ttf",
                          DECT2_SOURCE_DIR "/third_party/fonts/Inter-Regular.ttf"}) {
        std::ifstream f(p, std::ios::binary);
        if (f) return std::make_shared<std::vector<uint8_t>>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    }
    return nullptr;
}
static int inkCount(const std::vector<uint8_t>& a, const std::vector<uint8_t>& bg) { int n = 0; for (size_t i = 0; i < a.size(); i += 3) if (memcmp(&a[i], &bg[i], 3)) n++; return n; }

int main() {
    Renderer r;
    CK(r.setDefaultFont(readFont()));
    const int W = 320, H = 256;
    Layout l = defaultLayout("5.1", "LY1ABC");
    l.header.color1 = l.header.color2 = 0x112233;
    CK(l.header.text == "OnAir 5.1 LY1ABC");
    std::vector<uint8_t> a, base;
    r.render(l, W, H, base);
    CK(base[0] == 0x11 && base[1] == 0x22 && base[2] == 0x33);                  // header colour in the top row
    CK(base[((size_t)(H - 1) * W) * 3] == 0x20);                                // below the header: background
    int hdrInk = 0; for (int x = 0; x < 120; x++) if (base[((size_t)10 * W + x) * 3] != 0x11) hdrInk++;
    CK(hdrInk > 5);                                                              // header text pixels

    Layer t; t.kind = Layer::Text; t.text = "100"; t.sizePx = 48; t.x = 40; t.y = 100; t.gradient = true; t.color = 0xFF0000; t.color2 = 0x0000FF;
    l.layers = {t};
    r.render(l, W, H, a);
    CK(inkCount(a, base) > 100);
    // gradient: the top of the text is redder than its bottom
    long topR = 0, botB = 0;
    for (int y = 100; y < 150; y++) for (int x = 40; x < 140; x++) { const uint8_t* p = &a[((size_t)y * W + x) * 3]; if (p[0] > 150 && y < 125) topR++; if (p[2] > 150 && y >= 125) botB++; }
    CK(topR > 20 && botB > 20);
    // slashed zero adds ink
    Layout ls = l; ls.layers[0].slashedZero = true;
    std::vector<uint8_t> b; r.render(ls, W, H, b);
    CK(inkCount(b, base) > inkCount(a, base));
    // moved one pixel: the picture shifts by exactly 1 px
    Layout lm = l; lm.layers[0].x += 1;
    std::vector<uint8_t> c; r.render(lm, W, H, c);
    bool same = true;
    for (int y = 60; y < 200 && same; y++) for (int x = 20; x < 200; x++) if (memcmp(&a[((size_t)y * W + x) * 3], &c[((size_t)y * W + x + 1) * 3], 3)) { same = false; break; }
    CK(same);
    // rotation 90: the box becomes tall
    Layout lr = l; lr.layers[0].rotation = 90;
    const Box bx = r.bounds(lr.layers[0]);
    CK((bx.y1 - bx.y0) > (bx.x1 - bx.x0));
    std::vector<uint8_t> d; r.render(lr, W, H, d);
    CK(inkCount(d, base) > 100 && d != a);
    // vertical text is taller than wide
    Layout lv = l; lv.layers[0].vertical = true;
    int vw = 0, vh = 0; r.measure(lv.layers[0], vw, vh);
    CK(vh > vw);
    // JSON round trip
    Layout back; std::string err;
    CK(fromJson(toJson(ls), back, err));
    CK(back.layers.size() == 1 && back.layers[0].slashedZero && back.layers[0].gradient && back.header.text == ls.header.text);
    std::vector<uint8_t> e; r.render(back, W, H, e);
    CK(e == b);
    CK(!fromJson("{\"format\":\"x\"}", back, err));
    // border-only image layer (empty path): the border is drawn, the inside stays untouched
    {
        Layout lb = l; lb.layers.clear();
        Layer bl; bl.kind = Layer::Image; bl.x = 100; bl.y = 100; bl.w = 40; bl.h = 30; bl.borderW = 3; bl.borderColor = 0xFF8000;
        lb.layers = {bl};
        std::vector<uint8_t> o; r.render(lb, W, H, o);
        const uint8_t* e0 = &o[((size_t)101 * W + 120) * 3];                      // inside the top border
        CK(e0[0] == 0xFF && e0[1] == 0x80 && e0[2] == 0x00);
        CK(!memcmp(&o[((size_t)115 * W + 120) * 3], &base[((size_t)115 * W + 120) * 3], 3));   // inside: no placeholder
    }
    return testSummary("ham_sstveditor");
}
