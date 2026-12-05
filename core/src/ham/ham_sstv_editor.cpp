// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// SSTV picture editor, the part without a screen (ham_sstv_editor.h). Text is drawn with stb_truetype (the copy that comes with Dear ImGui,
// compiled here as static functions), into an RGBA box of its own that is then rotated onto the picture.
#include "dect2/ham/ham_sstv_editor.h"
#include "dect2/ham/ham_sstv.h"
#include "dect2/automation/json_mini.h"
#include "dect2/common/u8file.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#endif
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "imstb_truetype.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace dect2::ham::sstved {

namespace {

struct Font {
    std::shared_ptr<const std::vector<uint8_t>> data;
    stbtt_fontinfo info{};
    bool ok = false;
    bool load(std::shared_ptr<const std::vector<uint8_t>> d) {
        data = std::move(d);
        ok = false;
        if (!data || data->empty()) return false;
        const int off = stbtt_GetFontOffsetForIndex(data->data(), 0);
        ok = off >= 0 && stbtt_InitFont(&info, data->data(), off) != 0;
        return ok;
    }
};

uint32_t nextCp(const std::string& s, size_t& i) {
    const uint8_t c = (uint8_t)s[i++];
    int n = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    uint32_t cp = n == 3 ? (c & 0x07u) : n == 2 ? (c & 0x0Fu) : n == 1 ? (c & 0x1Fu) : c;
    while (n-- > 0 && i < s.size() && ((uint8_t)s[i] & 0xC0) == 0x80) cp = (cp << 6) | ((uint8_t)s[i++] & 0x3Fu);
    return cp;
}

std::vector<std::string> splitLines(const std::string& s) {
    std::vector<std::string> v(1);
    for (char c : s) {
        if (c == '\n') v.emplace_back();
        else if (c != '\r') v.back() += c;
    }
    return v;
}

inline int lerp8(int a, int b, double t) { return (int)std::lround(a + (b - a) * t); }
inline uint32_t mix(uint32_t c1, uint32_t c2, double t) {
    t = std::clamp(t, 0.0, 1.0);
    return ((uint32_t)lerp8((c1 >> 16) & 255, (c2 >> 16) & 255, t) << 16) | ((uint32_t)lerp8((c1 >> 8) & 255, (c2 >> 8) & 255, t) << 8) |
           (uint32_t)lerp8(c1 & 255, c2 & 255, t);
}

// the text of one layer drawn as coverage 0..255 in a box with a margin of m pixels on every side
struct TextMask {
    int w = 0, h = 0;   // the text box (without margin)
    std::vector<uint8_t> a;   // (w + 2m) x (h + 2m)
};

// thick anti-aliased segment, max-combined into the mask
void drawSegment(std::vector<uint8_t>& a, int W, int H, double x0, double y0, double x1, double y1, double thick) {
    const int bx0 = std::max(0, (int)std::floor(std::min(x0, x1) - thick - 1)), bx1 = std::min(W - 1, (int)std::ceil(std::max(x0, x1) + thick + 1));
    const int by0 = std::max(0, (int)std::floor(std::min(y0, y1) - thick - 1)), by1 = std::min(H - 1, (int)std::ceil(std::max(y0, y1) + thick + 1));
    const double dx = x1 - x0, dy = y1 - y0, L2 = dx * dx + dy * dy;
    for (int y = by0; y <= by1; y++)
        for (int x = bx0; x <= bx1; x++) {
            const double px = x + 0.5 - x0, py = y + 0.5 - y0;
            const double t = L2 > 0 ? std::clamp((px * dx + py * dy) / L2, 0.0, 1.0) : 0;
            const double d = std::hypot(px - t * dx, py - t * dy);
            const double c = std::clamp(thick / 2 + 0.5 - d, 0.0, 1.0);
            uint8_t& o = a[(size_t)y * W + x];
            o = (uint8_t)std::max<int>(o, (int)std::lround(c * 255));
        }
}

inline void sampleBilinear(const std::vector<uint8_t>& rgba, int W, int H, double fx, double fy, double out[4]) {
    // premultiplied bilinear; outside the buffer is transparent
    const int x0 = (int)std::floor(fx), y0 = (int)std::floor(fy);
    const double tx = fx - x0, ty = fy - y0;
    out[0] = out[1] = out[2] = out[3] = 0;
    for (int j = 0; j < 2; j++)
        for (int i = 0; i < 2; i++) {
            const int x = x0 + i, y = y0 + j;
            if (x < 0 || y < 0 || x >= W || y >= H) continue;
            const double wgt = (i ? tx : 1 - tx) * (j ? ty : 1 - ty);
            const uint8_t* p = &rgba[((size_t)y * W + x) * 4];
            const double al = p[3] / 255.0;
            out[0] += wgt * p[0] * al; out[1] += wgt * p[1] * al; out[2] += wgt * p[2] * al; out[3] += wgt * al;
        }
}

}  // namespace

struct Renderer::Impl {
    Font def;
    std::map<std::string, std::shared_ptr<Font>> fonts;
    std::map<std::string, std::shared_ptr<SstvPicture>> pics;   // null = could not be read

    Font* font(const std::string& path, std::string* warn) {
        if (path.empty()) return def.ok ? &def : nullptr;
        auto it = fonts.find(path);
        if (it == fonts.end()) {
            auto f = std::make_shared<Font>();
            auto bytes = std::make_shared<std::vector<uint8_t>>();
            if (FILE* fp = u8fopen(path, "rb")) {
                uint8_t b[65536];
                size_t n;
                while ((n = fread(b, 1, sizeof b, fp)) > 0 && bytes->size() < (48u << 20)) bytes->insert(bytes->end(), b, b + n);
                fclose(fp);
            }
            if (!f->load(bytes)) f.reset();
            it = fonts.emplace(path, f).first;
        }
        if (it->second) return it->second.get();
        if (warn) *warn += "font " + path + " not usable; ";
        return def.ok ? &def : nullptr;
    }
    std::shared_ptr<SstvPicture> pic(const std::string& path, std::string* warn) {
        auto it = pics.find(path);
        if (it == pics.end()) {
            auto p = std::make_shared<SstvPicture>();
            std::string err;
            if (!sstvLoadPicture(path, *p, err) || p->w <= 0 || p->h <= 0) p.reset();
            it = pics.emplace(path, p).first;
        }
        if (!it->second && warn) *warn += "picture " + path + " not readable; ";
        return it->second;
    }

    struct Metrics { float asc = 0, lineH = 0, scale = 0; };
    static Metrics metrics(Font& f, int px) {
        Metrics m;
        int a = 0, d = 0, g = 0;
        stbtt_GetFontVMetrics(&f.info, &a, &d, &g);
        m.scale = stbtt_ScaleForMappingEmToPixels(&f.info, (float)px);
        m.asc = a * m.scale;
        m.lineH = std::ceil((a - d + g) * m.scale);
        return m;
    }
    static float adv(Font& f, uint32_t cp, float scale) {
        int a = 0, l = 0;
        stbtt_GetCodepointHMetrics(&f.info, (int)cp, &a, &l);
        return a * scale;
    }

    // size of the text box
    void measureText(Font* f, const std::string& text, int px, bool vertical, int& w, int& h) {
        w = h = 0;
        px = std::clamp(px, 4, 400);
        if (!f) { w = px * (int)text.size() / 2; h = px; return; }
        const Metrics m = metrics(*f, px);
        const auto lines = splitLines(text);
        if (!vertical) {
            float mw = 0;
            for (const auto& ln : lines) {
                float lw = 0;
                for (size_t i = 0; i < ln.size();) lw += adv(*f, nextCp(ln, i), m.scale);
                mw = std::max(mw, lw);
            }
            w = (int)std::ceil(mw);
            h = (int)(m.lineH * lines.size());
        } else {
            int rows = 0;
            float colW = 0;
            for (const auto& ln : lines) {
                int r = 0;
                for (size_t i = 0; i < ln.size();) { colW = std::max(colW, adv(*f, nextCp(ln, i), m.scale)); r++; }
                rows = std::max(rows, r);
            }
            const int cw = (int)std::ceil(colW);
            w = cw * (int)lines.size();
            h = (int)(m.lineH * rows);
        }
        w = std::max(w, 1);
        h = std::max(h, 1);
    }

    // coverage of the text, margin m around the w x h box
    std::vector<uint8_t> drawMask(Font* f, const std::string& text, int px, bool vertical, bool slashed, int w, int h, int m) {
        const int W = w + 2 * m, H = h + 2 * m;
        std::vector<uint8_t> a((size_t)W * H, 0);
        if (!f) return a;
        px = std::clamp(px, 4, 400);
        const Metrics mt = metrics(*f, px);
        const auto lines = splitLines(text);
        int colW = 1;
        if (vertical) {
            for (const auto& ln : lines)
                for (size_t i = 0; i < ln.size();) colW = std::max(colW, (int)std::ceil(adv(*f, nextCp(ln, i), mt.scale)));
        }
        for (size_t li = 0; li < lines.size(); li++) {
            const std::string& ln = lines[li];
            float pen = 0;
            int row = 0;
            for (size_t i = 0; i < ln.size();) {
                const uint32_t cp = nextCp(ln, i);
                const float ad = adv(*f, cp, mt.scale);
                int gw = 0, gh = 0, xo = 0, yo = 0;
                unsigned char* b = stbtt_GetCodepointBitmap(&f->info, mt.scale, mt.scale, (int)cp, &gw, &gh, &xo, &yo);
                int gx, gy;
                if (!vertical) { gx = (int)std::lround(pen) + xo; gy = (int)std::lround(li * mt.lineH + mt.asc) + yo; pen += ad; }
                else { gx = (int)li * colW + (int)std::lround((colW - ad) / 2) + xo; gy = (int)std::lround(row * mt.lineH + mt.asc) + yo; row++; }
                if (b) {
                    for (int r = 0; r < gh; r++)
                        for (int c = 0; c < gw; c++) {
                            const int x = gx + c + m, y = gy + r + m;
                            if (x < 0 || y < 0 || x >= W || y >= H) continue;
                            uint8_t& o = a[(size_t)y * W + x];
                            o = std::max(o, b[(size_t)r * gw + c]);
                        }
                    stbtt_FreeBitmap(b, nullptr);
                }
                if (slashed && cp == '0' && gw > 0 && gh > 0) {
                    const double t = std::max(1.0, px / 14.0);
                    drawSegment(a, W, H, gx + m, gy + gh + m, gx + gw + m, gy + m, t);
                }
            }
        }
        return a;
    }

    struct Text {
        std::string text, fontPath;
        int px = 16;
        uint32_t color = 0xFFFFFF, shadowColor = 0;
        bool shadow = false, gradient = false, gradV = true, vertical = false, slashed = false;
        int dx = 0, dy = 0;
        uint32_t color2 = 0;
        double rot = 0;
    };

    // draw a text onto an RGB canvas; (x, y) = top-left of the unrotated box
    void drawText(std::vector<uint8_t>& rgb, int W, int H, int x, int y, const Text& t, std::string* warn) {
        Font* f = font(t.fontPath, warn);
        int tw = 0, th = 0;
        measureText(f, t.text, t.px, t.vertical, tw, th);
        const int m = (t.shadow ? std::max(std::abs(t.dx), std::abs(t.dy)) : 0) + 2;
        const std::vector<uint8_t> mask = drawMask(f, t.text, t.px, t.vertical, t.slashed, tw, th, m);
        const int BW = tw + 2 * m, BH = th + 2 * m;
        std::vector<uint8_t> loc((size_t)BW * BH * 4, 0);   // straight RGBA
        auto cover = [&](int bx, int by) -> int { return bx < 0 || by < 0 || bx >= BW || by >= BH ? 0 : mask[(size_t)by * BW + bx]; };
        for (int by = 0; by < BH; by++)
            for (int bx = 0; bx < BW; bx++) {
                const int ca = cover(bx, by);
                const int sa = t.shadow ? cover(bx - t.dx, by - t.dy) : 0;
                uint32_t fill = t.color;
                if (t.gradient) fill = mix(t.color, t.color2, t.gradV ? (by - m + 0.5) / th : (bx - m + 0.5) / tw);
                const double a1 = ca / 255.0, a0 = sa / 255.0;
                const double ao = a1 + a0 * (1 - a1);
                uint8_t* p = &loc[((size_t)by * BW + bx) * 4];
                if (ao <= 0) continue;
                const int r1 = (fill >> 16) & 255, g1 = (fill >> 8) & 255, b1 = fill & 255;
                const int r0 = (t.shadowColor >> 16) & 255, g0 = (t.shadowColor >> 8) & 255, b0 = t.shadowColor & 255;
                p[0] = (uint8_t)std::lround((r1 * a1 + r0 * a0 * (1 - a1)) / ao);
                p[1] = (uint8_t)std::lround((g1 * a1 + g0 * a0 * (1 - a1)) / ao);
                p[2] = (uint8_t)std::lround((b1 * a1 + b0 * a0 * (1 - a1)) / ao);
                p[3] = (uint8_t)std::lround(ao * 255);
            }
        // onto the canvas, rotated about the centre of the text box
        const double th0 = t.rot * 3.14159265358979323846 / 180.0, cs = std::cos(th0), sn = std::sin(th0);
        const double cx = x + tw / 2.0, cy = y + th / 2.0;
        const double hw = BW / 2.0, hh = BH / 2.0;
        const double ex = std::fabs(hw * cs) + std::fabs(hh * sn), ey = std::fabs(hw * sn) + std::fabs(hh * cs);
        const int x0 = std::max(0, (int)std::floor(cx - ex)), x1 = std::min(W, (int)std::ceil(cx + ex));
        const int y0 = std::max(0, (int)std::floor(cy - ey)), y1 = std::min(H, (int)std::ceil(cy + ey));
        for (int py = y0; py < y1; py++)
            for (int px = x0; px < x1; px++) {
                const double dxp = px + 0.5 - cx, dyp = py + 0.5 - cy;
                const double lx = dxp * cs + dyp * sn, ly = -dxp * sn + dyp * cs;
                double s[4];
                sampleBilinear(loc, BW, BH, lx + tw / 2.0 + m - 0.5, ly + th / 2.0 + m - 0.5, s);
                if (s[3] <= 0.001) continue;
                uint8_t* d = &rgb[((size_t)py * W + px) * 3];
                for (int k = 0; k < 3; k++) d[k] = (uint8_t)std::clamp((int)std::lround(s[k] + d[k] * (1 - s[3])), 0, 255);
            }
    }
};

Renderer::Renderer() : p_(new Impl) {}
Renderer::~Renderer() = default;

bool Renderer::setDefaultFont(std::shared_ptr<const std::vector<uint8_t>> ttf) { return p_->def.load(std::move(ttf)); }
bool Renderer::hasDefaultFont() const { return p_->def.ok; }
void Renderer::clearCaches() { p_->fonts.clear(); p_->pics.clear(); }

void Renderer::measure(const Layer& l, int& w, int& h) {
    if (l.kind == Layer::Image) { w = std::max(1, l.w); h = std::max(1, l.h); return; }
    p_->measureText(p_->font(l.fontPath, nullptr), l.text, l.sizePx, l.vertical, w, h);
}

static Box rotBox(int x, int y, int w, int h, double deg) {
    const double r = deg * 3.14159265358979323846 / 180.0, cs = std::cos(r), sn = std::sin(r);
    const double ex = (std::fabs(w * cs) + std::fabs(h * sn)) / 2, ey = (std::fabs(w * sn) + std::fabs(h * cs)) / 2;
    const double cx = x + w / 2.0, cy = y + h / 2.0;
    return {(int)std::floor(cx - ex), (int)std::floor(cy - ey), (int)std::ceil(cx + ex), (int)std::ceil(cy + ey)};
}

Box Renderer::bounds(const Layer& l) {
    int w = 0, h = 0;
    measure(l, w, h);
    return rotBox(l.x, l.y, w, h, l.kind == Layer::Text ? l.rotation : 0);
}

Box Renderer::headerBounds(const Header& h, int w) { return {0, 0, w, std::max(1, h.height)}; }

void Renderer::render(const Layout& l, int W, int H, std::vector<uint8_t>& rgb, std::string* warn) {
    rgb.assign((size_t)W * H * 3, 0);
    for (size_t i = 0; i < (size_t)W * H; i++) {
        rgb[i * 3] = (l.backgroundColor >> 16) & 255; rgb[i * 3 + 1] = (l.backgroundColor >> 8) & 255; rgb[i * 3 + 2] = l.backgroundColor & 255;
    }
    auto blit = [&](const SstvPicture& pic, int x, int y, int w, int h) {   // bilinear scale into the box
        for (int dy = 0; dy < h; dy++) {
            const int py = y + dy;
            if (py < 0 || py >= H) continue;
            const double sy = std::clamp((dy + 0.5) * pic.h / h - 0.5, 0.0, pic.h - 1.0);
            const int y0 = (int)sy, y1 = std::min(pic.h - 1, y0 + 1);
            const double ty = sy - y0;
            for (int dx = 0; dx < w; dx++) {
                const int px = x + dx;
                if (px < 0 || px >= W) continue;
                const double sx = std::clamp((dx + 0.5) * pic.w / w - 0.5, 0.0, pic.w - 1.0);
                const int x0 = (int)sx, x1 = std::min(pic.w - 1, x0 + 1);
                const double tx = sx - x0;
                for (int k = 0; k < 3; k++) {
                    const double v = (pic.rgb[((size_t)y0 * pic.w + x0) * 3 + k] * (1 - tx) + pic.rgb[((size_t)y0 * pic.w + x1) * 3 + k] * tx) * (1 - ty) +
                                     (pic.rgb[((size_t)y1 * pic.w + x0) * 3 + k] * (1 - tx) + pic.rgb[((size_t)y1 * pic.w + x1) * 3 + k] * tx) * ty;
                    rgb[((size_t)py * W + px) * 3 + k] = (uint8_t)std::clamp((int)std::lround(v), 0, 255);
                }
            }
        }
    };
    if (!l.background.empty())
        if (auto pic = p_->pic(l.background, warn)) blit(*pic, 0, 0, W, H);

    for (const Layer& ly : l.layers) {
        if (ly.kind == Layer::Image) {
            auto pic = p_->pic(ly.path, warn);
            if (!pic && !ly.path.empty()) continue;   // an empty path is a border-only box (MMSSTV import): draw the border, no placeholder
            const int w = std::max(1, ly.w), h = std::max(1, ly.h);
            if (pic) blit(*pic, ly.x, ly.y, w, h);
            for (int by = 0; by < h && ly.borderW > 0; by++)
                for (int bx = 0; bx < w; bx++) {
                    if (bx >= ly.borderW && bx < w - ly.borderW && by >= ly.borderW && by < h - ly.borderW) { bx = w - ly.borderW - 1; continue; }
                    const int px = ly.x + bx, py = ly.y + by;
                    if (px < 0 || py < 0 || px >= W || py >= H) continue;
                    uint8_t* d = &rgb[((size_t)py * W + px) * 3];
                    d[0] = (ly.borderColor >> 16) & 255; d[1] = (ly.borderColor >> 8) & 255; d[2] = ly.borderColor & 255;
                }
        } else {
            Impl::Text t;
            t.text = ly.text; t.fontPath = ly.fontPath; t.px = ly.sizePx; t.color = ly.color; t.shadow = ly.shadow; t.shadowColor = ly.shadowColor;
            t.dx = ly.shadowDx; t.dy = ly.shadowDy; t.gradient = ly.gradient; t.color2 = ly.color2; t.gradV = ly.gradientVertical;
            t.rot = ly.rotation; t.vertical = ly.vertical; t.slashed = ly.slashedZero;
            p_->drawText(rgb, W, H, ly.x, ly.y, t, warn);
        }
    }

    // the header is drawn last, so it stays visible over the pictures
    const Header& hd = l.header;
    if (hd.enabled && hd.height > 0) {
        const int hh = std::min(hd.height, H);
        for (int y = 0; y < hh; y++)
            for (int x = 0; x < W; x++) {
                const uint32_t c = mix(hd.color1, hd.color2, hd.vertical ? (hh > 1 ? (double)y / (hh - 1) : 0) : (W > 1 ? (double)x / (W - 1) : 0));
                uint8_t* d = &rgb[((size_t)y * W + x) * 3];
                d[0] = (c >> 16) & 255; d[1] = (c >> 8) & 255; d[2] = c & 255;
            }
        Impl::Text t;
        t.text = hd.text; t.fontPath = hd.fontPath; t.px = hd.sizePx; t.color = hd.textColor; t.slashed = hd.slashedZero;
        int tw = 0, th = 0;
        p_->measureText(p_->font(t.fontPath, warn), t.text, t.px, false, tw, th);
        p_->drawText(rgb, W, hh, 4, (hh - th) / 2, t, warn);   // clipped to the bar
    }
}

std::string headerText(const std::string& version, const std::string& callsign) {
    std::string s = "OnAir";
    if (!version.empty()) s += " " + version;
    if (!callsign.empty()) s += " " + callsign;
    return s;
}

Layout defaultLayout(const std::string& version, const std::string& callsign) {
    Layout l;
    l.header.text = headerText(version, callsign);
    return l;
}

std::string ppmBytes(int w, int h, const std::vector<uint8_t>& rgb) {
    char hd[64];
    const int n = snprintf(hd, sizeof hd, "P6\n%d %d\n255\n", w, h);
    std::string o(hd, (size_t)n);
    o.append((const char*)rgb.data(), rgb.size());
    return o;
}

// ---- JSON ----
namespace J = dect2::automation::json;

static J::Value col(uint32_t c) { return J::Value::number((double)c); }

std::string toJson(const Layout& l) {
    J::Value r = J::Value::object();
    r.set("format", J::Value::string("onair-sstv-layout"));
    r.set("version", J::Value::number(1));
    r.set("background", J::Value::string(l.background));
    r.set("backgroundColor", col(l.backgroundColor));
    J::Value h = J::Value::object();
    h.set("enabled", J::Value::boolean(l.header.enabled));
    h.set("text", J::Value::string(l.header.text));
    h.set("height", J::Value::number(l.header.height));
    h.set("size", J::Value::number(l.header.sizePx));
    h.set("textColor", col(l.header.textColor));
    h.set("color1", col(l.header.color1));
    h.set("color2", col(l.header.color2));
    h.set("vertical", J::Value::boolean(l.header.vertical));
    h.set("slashedZero", J::Value::boolean(l.header.slashedZero));
    h.set("font", J::Value::string(l.header.fontPath));
    r.set("header", h);
    J::Value arr = J::Value::array();
    for (const Layer& y : l.layers) {
        J::Value o = J::Value::object();
        o.set("kind", J::Value::string(y.kind == Layer::Image ? "image" : "text"));
        o.set("x", J::Value::number(y.x));
        o.set("y", J::Value::number(y.y));
        if (y.kind == Layer::Image) {
            o.set("path", J::Value::string(y.path));
            o.set("w", J::Value::number(y.w));
            o.set("h", J::Value::number(y.h));
            o.set("borderW", J::Value::number(y.borderW));
            o.set("borderColor", col(y.borderColor));
        } else {
            o.set("text", J::Value::string(y.text));
            o.set("font", J::Value::string(y.fontPath));
            o.set("size", J::Value::number(y.sizePx));
            o.set("color", col(y.color));
            o.set("shadow", J::Value::boolean(y.shadow));
            o.set("shadowColor", col(y.shadowColor));
            o.set("shadowDx", J::Value::number(y.shadowDx));
            o.set("shadowDy", J::Value::number(y.shadowDy));
            o.set("gradient", J::Value::boolean(y.gradient));
            o.set("color2", col(y.color2));
            o.set("gradientVertical", J::Value::boolean(y.gradientVertical));
            o.set("rotation", J::Value::number(y.rotation));
            o.set("vertical", J::Value::boolean(y.vertical));
            o.set("slashedZero", J::Value::boolean(y.slashedZero));
        }
        arr.push(o);
    }
    r.set("layers", arr);
    return J::dump(r, true);
}

bool fromJson(const std::string& json, Layout& out, std::string& err) {
    J::Value r;
    if (!J::parse(json, r, err)) return false;
    if (r.type != J::Value::Obj || r.str("format") != "onair-sstv-layout") { err = "not an OnAir SDR SSTV layout"; return false; }
    auto c = [](const J::Value& v, const char* k, uint32_t d) { return (uint32_t)((long long)v.num(k, d) & 0xFFFFFF); };
    auto ci = [](const J::Value& v, const char* k, int d, int lo, int hi) { return std::clamp((int)v.num(k, d), lo, hi); };
    Layout l;
    l.background = r.str("background");
    l.backgroundColor = c(r, "backgroundColor", l.backgroundColor);
    if (const J::Value* h = r.get("header")) {
        l.header.enabled = h->flag("enabled", true);
        l.header.text = h->str("text");
        l.header.height = ci(*h, "height", 24, 1, 400);
        l.header.sizePx = ci(*h, "size", 16, 4, 400);
        l.header.textColor = c(*h, "textColor", l.header.textColor);
        l.header.color1 = c(*h, "color1", l.header.color1);
        l.header.color2 = c(*h, "color2", l.header.color2);
        l.header.vertical = h->flag("vertical");
        l.header.slashedZero = h->flag("slashedZero");
        l.header.fontPath = h->str("font");
    } else l.header.enabled = false;
    if (const J::Value* a = r.get("layers"); a && a->type == J::Value::Arr) {
        for (const J::Value& o : a->a) {
            if (l.layers.size() >= 200) break;
            Layer y;
            y.kind = o.str("kind") == "image" ? Layer::Image : Layer::Text;
            y.x = ci(o, "x", 0, -4000, 4000);
            y.y = ci(o, "y", 0, -4000, 4000);
            if (y.kind == Layer::Image) {
                y.path = o.str("path");
                y.w = ci(o, "w", 64, 1, 4000);
                y.h = ci(o, "h", 48, 1, 4000);
                y.borderW = ci(o, "borderW", 0, 0, 100);
                y.borderColor = c(o, "borderColor", y.borderColor);
            } else {
                y.text = o.str("text");
                y.fontPath = o.str("font");
                y.sizePx = ci(o, "size", 24, 4, 400);
                y.color = c(o, "color", y.color);
                y.shadow = o.flag("shadow");
                y.shadowColor = c(o, "shadowColor", y.shadowColor);
                y.shadowDx = ci(o, "shadowDx", 2, -50, 50);
                y.shadowDy = ci(o, "shadowDy", 2, -50, 50);
                y.gradient = o.flag("gradient");
                y.color2 = c(o, "color2", y.color2);
                y.gradientVertical = o.flag("gradientVertical", true);
                y.rotation = std::clamp(o.num("rotation", 0), -360.0, 360.0);
                y.vertical = o.flag("vertical");
                y.slashedZero = o.flag("slashedZero");
            }
            l.layers.push_back(std::move(y));
        }
    }
    out = std::move(l);
    return true;
}

}  // namespace dect2::ham::sstved
