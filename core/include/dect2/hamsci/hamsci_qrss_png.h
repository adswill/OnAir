// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// QRSS / DFCW picture with axes for PNG export: the grabber's spectrogram (time along x, audio frequency up y, the panel's colours) with a
// frequency scale in Hz on the left, a UTC time scale along the bottom and a title with the mode, the dial frequency, the UTC date and time.
// Pure: the picture is returned as RGBA; the file is written by the app. Also the UTC calendar and the PNG file name.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace dect2::hamsci {

struct QrssPngInfo {
    std::string label = "QRSS";   // first word of the title ("QRSS" or "DFCW")
    double centreHz = 0;          // audio frequency of the window centre
    double spanHz = 0;            // width of the window in Hz: the rows span it, bottom to top
    double rowSec = 0;            // seconds per column
    double dialMhz = 0;           // receiver frequency for the title and the file name; 0 = not known
    long long endUtc = 0;         // UTC (unix seconds) of the newest column
};

struct QrssPng {
    int w = 0, h = 0;
    int plotX = 0, plotY = 0, plotW = 0, plotH = 0;   // the spectrogram area inside the picture
    std::vector<uint8_t> rgba;                        // w * h * 4 bytes, row by row from the top
};

// rows[r][b]: column r is one row of the grabber (oldest first), bin b is the audio frequency centre - span / 2 + span * b / bins.
// Power in dB over the noise floor, drawn the way the panel draws it. Empty or non-finite values stay background.
QrssPng composeQrssPng(const std::vector<std::vector<float>>& rows, const QrssPngInfo& info);

struct CivilDate {
    int year = 1970, month = 1, day = 1, hour = 0, minute = 0, second = 0;
};
CivilDate civilUtc(long long unixSec);

// qrss_<dial frequency in whole Hz>_<YYYYMMDD>.png (UTC date); withTime adds _<HHMMSS> for a manual save. Dial 0 gives "qrss_0_...".
std::string qrssPngName(double dialMhz, long long utcSec, bool withTime = false);

}  // namespace dect2::hamsci
