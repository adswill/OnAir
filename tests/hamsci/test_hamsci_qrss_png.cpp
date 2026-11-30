// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// QRSS PNG picture with axes: size, the axis lines and the spectrogram cells at known places, text pixels in the title and the scales, a non-finite
// value left as background, UTC calendar and the file name format (qrss_<Hz>_<YYYYMMDD>.png).
#include "dect2/hamsci/hamsci_qrss_png.h"
#include "hamsci_testutil.h"
using namespace dect2::hamsci;

static bool isColour(const QrssPng& p, int x, int y, const uint8_t* c) {
    const size_t i = ((size_t)y * p.w + x) * 4;
    return p.rgba[i] == c[0] && p.rgba[i + 1] == c[1] && p.rgba[i + 2] == c[2];
}

static int countColour(const QrssPng& p, int x0, int y0, int x1, int y1, const uint8_t* c) {
    int n = 0;
    for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) n += isColour(p, x, y, c) ? 1 : 0;
    return n;
}

int main() {
    const uint8_t axis[3] = {120, 126, 140}, bg[3] = {10, 12, 18}, text[3] = {200, 205, 210}, title[3] = {230, 235, 240}, hot[3] = {255, 216, 90};
    const long long t0 = 1796040000;   // 2026-11-30 12:00:00 UTC

    // calendar and names
    {
        const CivilDate c = civilUtc(t0);
        CHECK(c.year == 2026 && c.month == 11 && c.day == 30 && c.hour == 12 && c.minute == 0 && c.second == 0, "civilUtc %d-%d-%d %d:%d", c.year, c.month, c.day, c.hour, c.minute);
        const CivilDate e = civilUtc(0);
        CHECK(e.year == 1970 && e.month == 1 && e.day == 1, "epoch");
        const CivilDate l = civilUtc(1796040000 + 13 * 3600 - 1);   // 00:59:59 next day
        CHECK(l.day == 1 && l.month == 12 && l.hour == 0, "day roll");
        CHECK(qrssPngName(14.0956, t0) == "qrss_14095600_20261130.png", "name %s", qrssPngName(14.0956, t0).c_str());
        CHECK(qrssPngName(14.0956, t0, true) == "qrss_14095600_20261130_120000.png", "timed name");
        CHECK(qrssPngName(0, t0) == "qrss_0_20261130.png", "unknown dial name");
    }

    // empty picture: size, axes, title and scale text
    {
        QrssPngInfo info;
        info.centreHz = 1000; info.spanHz = 12; info.rowSec = 3; info.dialMhz = 14.0956; info.endUtc = t0;
        const QrssPng p = composeQrssPng({}, info);
        CHECK(p.w == 1064 && p.h == 460, "size %dx%d", p.w, p.h);
        CHECK(p.rgba.size() == (size_t)p.w * p.h * 4, "rgba size");
        CHECK(p.plotX == 92 && p.plotY == 48 && p.plotW == 960 && p.plotH == 360, "plot rect");
        CHECK(isColour(p, p.plotX - 1, p.plotY + 100, axis), "left axis line");
        CHECK(isColour(p, p.plotX + 300, p.plotY + p.plotH, axis), "bottom axis line");
        CHECK(isColour(p, p.plotX + 300, p.plotY + 200, bg), "empty plot is background");
        CHECK(countColour(p, 0, 0, p.w, 24, title) > 50, "title text pixels");
        CHECK(countColour(p, 0, p.plotY, p.plotX - 9, p.plotY + p.plotH, text) > 50, "frequency labels");
        CHECK(countColour(p, p.plotX, p.plotY + p.plotH + 6, p.w, p.h, text) > 50, "time labels");
    }

    // a strong bin in the top row of the window and a non-finite value: the cell is drawn, the NaN is not
    {
        QrssPngInfo info;
        info.centreHz = 1000; info.spanHz = 12; info.rowSec = 3; info.endUtc = t0;
        std::vector<std::vector<float>> rows(100, std::vector<float>(20, -100.f));
        rows[50][19] = 30.f;
        rows[10][0] = std::nanf("");
        const QrssPng p = composeQrssPng(rows, info);
        const int x = p.plotX + 50 * p.plotW / 100 + 1;
        CHECK(isColour(p, x, p.plotY, hot), "top bin of column 50 drawn");
        CHECK(isColour(p, x, p.plotY + p.plotH - 1, bg), "bottom bin empty");
        CHECK(isColour(p, p.plotX + 10 * p.plotW / 100 + 1, p.plotY + p.plotH - 1, bg), "NaN left as background");
    }

    std::printf("%s\n", g_fails ? "FAILED" : "hamsci_qrss_png: all checks pass");
    return g_fails ? 1 : 0;
}
