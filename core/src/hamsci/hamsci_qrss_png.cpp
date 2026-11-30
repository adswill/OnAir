// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#include "dect2/hamsci/hamsci_qrss_png.h"
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>

namespace dect2::hamsci {
namespace {

constexpr int kPlotW = 960, kPlotH = 360, kLeft = 92, kTop = 48, kRight = 12, kBottom = 52;
constexpr int kScale = 2, kAdvance = 6 * kScale, kGlyphH = 7 * kScale;
const uint8_t kBg[3] = {20, 22, 28}, kPlotBg[3] = {10, 12, 18}, kAxis[3] = {120, 126, 140}, kText[3] = {200, 205, 210}, kTitle[3] = {230, 235, 240};

// 5 x 7 capitals, digits and signs, rows top to bottom, bit 4 is the left column (the same letter shapes as the fax chart)
struct Glyph { char c; uint8_t r[7]; };
const Glyph kFont[] = {
    {'A', {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}}, {'B', {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E}},
    {'C', {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E}}, {'D', {0x1E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1E}},
    {'E', {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F}}, {'F', {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10}},
    {'G', {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F}}, {'H', {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}},
    {'I', {0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}}, {'J', {0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C}},
    {'K', {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11}}, {'L', {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F}},
    {'M', {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11}}, {'N', {0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11}},
    {'O', {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}}, {'P', {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10}},
    {'Q', {0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D}}, {'R', {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11}},
    {'S', {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E}}, {'T', {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}},
    {'U', {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}}, {'V', {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04}},
    {'W', {0x11, 0x11, 0x11, 0x15, 0x15, 0x1B, 0x11}}, {'X', {0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11}},
    {'Y', {0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04}}, {'Z', {0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F}},
    {'0', {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}}, {'1', {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E}},
    {'2', {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F}}, {'3', {0x1E, 0x01, 0x01, 0x0E, 0x01, 0x01, 0x1E}},
    {'4', {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}}, {'5', {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E}},
    {'6', {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}}, {'7', {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}},
    {'8', {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}}, {'9', {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C}},
    {'-', {0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00}}, {':', {0x00, 0x04, 0x00, 0x00, 0x00, 0x04, 0x00}},
    {'.', {0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C}}, {'/', {0x01, 0x01, 0x02, 0x04, 0x08, 0x10, 0x10}},
};

class Canvas {
public:
    Canvas(int w, int h) : w_(w), h_(h), px_((size_t)w * (size_t)h * 4, 0) {}
    void set(int x, int y, const uint8_t* c) {
        if (x < 0 || y < 0 || x >= w_ || y >= h_) return;
        uint8_t* p = &px_[((size_t)y * (size_t)w_ + (size_t)x) * 4];
        p[0] = c[0]; p[1] = c[1]; p[2] = c[2]; p[3] = 255;
    }
    void fill(int x0, int y0, int x1, int y1, const uint8_t* c) {
        for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) set(x, y, c);
    }
    static int textWidth(const std::string& s) { return s.empty() ? 0 : (int)s.size() * kAdvance - kScale; }
    void text(int x, int y, const std::string& s, const uint8_t* c) {
        for (char ch : s) {
            for (const Glyph& g : kFont) {
                if (g.c != ch) continue;
                for (int ry = 0; ry < 7; ry++) for (int rx = 0; rx < 5; rx++) if ((g.r[ry] >> (4 - rx)) & 1)
                    for (int dy = 0; dy < kScale; dy++) for (int dx = 0; dx < kScale; dx++) set(x + rx * kScale + dx, y + ry * kScale + dy, c);
                break;
            }
            x += kAdvance;   // a space or an unknown character keeps its place
        }
    }
    std::vector<uint8_t> take() { return std::move(px_); }

private:
    int w_, h_;
    std::vector<uint8_t> px_;
};

std::string fmt(const char* f, ...) __attribute__((format(printf, 1, 2)));
std::string fmt(const char* f, ...) {
    char b[160];
    va_list ap;
    va_start(ap, f);
    std::vsnprintf(b, sizeof b, f, ap);
    va_end(ap);
    return b;
}

}  // namespace

CivilDate civilUtc(long long t) {
    long long days = t / 86400;
    if (t % 86400 < 0) days--;
    const long long secOfDay = t - days * 86400;
    const long long z = days + 719468;
    const long long era = (z >= 0 ? z : z - 146096) / 146097;
    const long long doe = z - era * 146097;
    const long long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const long long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const long long mp = (5 * doy + 2) / 153;
    CivilDate c;
    c.day = (int)(doy - (153 * mp + 2) / 5 + 1);
    c.month = (int)(mp < 10 ? mp + 3 : mp - 9);
    c.year = (int)(yoe + era * 400 + (c.month <= 2 ? 1 : 0));
    c.hour = (int)(secOfDay / 3600);
    c.minute = (int)(secOfDay % 3600 / 60);
    c.second = (int)(secOfDay % 60);
    return c;
}

std::string qrssPngName(double dialMhz, long long utcSec, bool withTime) {
    const CivilDate c = civilUtc(utcSec);
    const long long hz = dialMhz > 0 ? std::llround(dialMhz * 1e6) : 0;
    const std::string date = fmt("%04d%02d%02d", c.year, c.month, c.day);
    if (!withTime) return fmt("qrss_%lld_", hz) + date + ".png";
    return fmt("qrss_%lld_", hz) + date + fmt("_%02d%02d%02d.png", c.hour, c.minute, c.second);
}

QrssPng composeQrssPng(const std::vector<std::vector<float>>& rows, const QrssPngInfo& info) {
    const int W = kLeft + kPlotW + kRight, H = kTop + kPlotH + kBottom;
    Canvas cv(W, H);
    cv.fill(0, 0, W, H, kBg);
    cv.fill(kLeft, kTop, kLeft + kPlotW, kTop + kPlotH, kPlotBg);

    // the spectrogram, nearest sample per pixel
    const size_t R = rows.size();
    if (R > 0) {
        for (int px = 0; px < kPlotW; px++) {
            const auto& row = rows[std::min(R - 1, (size_t)px * R / kPlotW)];
            const size_t B = row.size();
            if (B == 0) continue;
            for (int py = 0; py < kPlotH; py++) {
                const size_t b = std::min(B - 1, (size_t)(kPlotH - 1 - py) * B / kPlotH);
                const float x = row[b];
                if (!std::isfinite(x)) continue;
                const float v = std::clamp((x - 2.f) / 22.f, 0.f, 1.f);
                if (v < 0.05f) continue;
                const int g = (int)(40 + 215 * v);
                const uint8_t c[3] = {(uint8_t)g, (uint8_t)(g * 0.85f), (uint8_t)(60 * v + 30)};
                cv.set(kLeft + px, kTop + py, c);
            }
        }
    }

    // axes
    cv.fill(kLeft - 1, kTop, kLeft, kTop + kPlotH, kAxis);
    cv.fill(kLeft - 1, kTop + kPlotH, kLeft + kPlotW, kTop + kPlotH + 1, kAxis);
    const double fBottom = info.centreHz - info.spanHz / 2;
    cv.text(4, kTop - kGlyphH - 6, "HZ", kText);
    for (int i = 0; i <= 4; i++) {   // frequency: five labels, the top one is the highest frequency
        const int y = std::clamp(kTop + kPlotH - i * kPlotH / 4, kTop, kTop + kPlotH);
        cv.fill(kLeft - 5, y, kLeft - 1, y + 1, kAxis);
        const std::string s = fmt("%.1f", fBottom + info.spanHz * i / 4.0);
        cv.text(kLeft - 9 - Canvas::textWidth(s), std::max(0, y - kGlyphH / 2), s, kText);
    }
    const double spanSec = (double)R * info.rowSec;
    const double tStart = (double)info.endUtc - spanSec;
    for (int i = 0; i <= 4; i++) {   // UTC time: five labels, the last one is the newest column
        const int x = std::min(kLeft + kPlotW - 1, kLeft + i * kPlotW / 4);
        cv.fill(x, kTop + kPlotH + 1, x + 1, kTop + kPlotH + 5, kAxis);
        const CivilDate c = civilUtc((long long)std::llround(tStart + spanSec * i / 4.0));
        const std::string s = fmt("%02d:%02d", c.hour, c.minute);
        const int tw = Canvas::textWidth(s);
        const int x0 = i == 0 ? kLeft : i == 4 ? kLeft + kPlotW - tw : x - tw / 2;
        cv.text(x0, kTop + kPlotH + 8, s, kText);
    }
    cv.text(kLeft + kPlotW - Canvas::textWidth("UTC"), kTop + kPlotH + 8 + kGlyphH + 4, "UTC", kText);

    // title: mode, dial frequency, UTC date and time
    const CivilDate n = civilUtc(info.endUtc);
    std::string title = info.label;
    if (info.dialMhz > 0) title += fmt(" %.4f MHZ", info.dialMhz);
    title += fmt(" %04d-%02d-%02d %02d:%02d UTC", n.year, n.month, n.day, n.hour, n.minute);
    cv.text(kLeft, 10, title, kTitle);

    QrssPng out;
    out.w = W; out.h = H;
    out.plotX = kLeft; out.plotY = kTop; out.plotW = kPlotW; out.plotH = kPlotH;
    out.rgba = cv.take();
    return out;
}

}  // namespace dect2::hamsci
