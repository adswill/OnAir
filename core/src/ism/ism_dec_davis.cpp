// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// ISM sensors, the 4.9 addition: Davis Instruments Vantage Pro2 / Vantage Vue integrated sensor suite (ISS), 868 MHz (EU) and 915 MHz (US).
//
// The format is taken from the DavisRFM69 project's wiki page "Message Protocol" and DavisRFM69.cpp / .h (https://github.com/dekay/DavisRFM69):
// facts only, the code is our own. 2-FSK / GFSK, 19.2 kbit/s, deviation about 4.8 kHz; 4 x 0xAA preamble, sync word 0xCB 0x89, then 10 bytes
// with every byte sent LSB first (bit-reversed on air). CRC-16/CCITT (poly 0x1021, init 0) over logical bytes 0 .. 5, stored high byte first
// in bytes 6 and 7.
//   byte 0   high nibble: packet type; bit 3: battery low; low 3 bits: transmitter id 0 .. 7 (shown as 1 .. 8)
//   byte 1   wind speed, mph
//   byte 2   wind direction, raw
//   byte 3-5 value of the packet type
// The transmitter hops over 5 (EU) or 51 (US) channels, one every 2.5625 s per id. The decoder is stateless: it decodes whatever burst the
// receiver hands it, so every hop channel inside a wide capture is heard; on a narrow capture only the channel the radio is on is heard
// (the hops are not followed).
//
// Where the wiki and the receivers in use disagree, the most common convention is taken:
//   * temperature: signed 12 bit value in tenths of a degree F in bytes 3-4 (raw 16 bit >> 4), shown in C and F
//   * humidity: 10 bit, tenths of a percent: (high nibble of byte 4 << 8 | byte 3) / 10
//   * wind direction: raw * 360 / 255 (the other formula in use is raw * 360 / 256, about 1.4 degrees less at the top)
//   * battery bit 3: 1 = low
#include "ism_internal.h"

namespace dect2 {
namespace ism_detail {

namespace {
uint8_t rev8(uint8_t x) {
    x = (uint8_t)((x & 0xF0) >> 4 | (x & 0x0F) << 4);
    x = (uint8_t)((x & 0xCC) >> 2 | (x & 0x33) << 2);
    return (uint8_t)((x & 0xAA) >> 1 | (x & 0x55) << 1);
}
} // namespace

void decDavis(Bits& B, Out& out) {
    static const uint8_t pre[3] = {0xAA, 0xCB, 0x89};   // the last preamble byte and the sync word
    for (int row = 0; row < B.rows(); row++) {
        const unsigned s = B.search(row, 0, pre, 24);
        if (s >= B.n[row] || B.n[row] - s < 24 + 64) continue;
        uint8_t b[10] = {0};
        const unsigned nb = std::min<unsigned>(10, (B.n[row] - s - 24) / 8);
        B.extract(row, s + 24, b, nb * 8);
        for (unsigned i = 0; i < 8; i++) b[i] = rev8(b[i]);   // bytes 8 and 9 are not used
        if (ismCrc16(b, 6, 0x1021, 0x0000) != (uint16_t)((b[6] << 8) | b[7])) continue;
        const int type = b[0] >> 4;
        IsmReading R = mk("Davis-VantagePro2", "Weather", decs((b[0] & 7) + 1), "CRC");
        R.battery = (b[0] & 0x08) ? 0 : 1;
        R.add("Wind speed", b[1] * 1.609344, "km/h", 1);
        R.add("Wind direction", b[2] * 360.0 / 255.0, "deg", 0);
        const int v16 = (b[3] << 8) | b[4];
        switch (type) {
        case 0x8: {   // outside temperature
            const double tf = (int)((int16_t)(uint16_t)v16 >> 4) / 10.0;   // the signed 16 bit value shifted right: signed 12 bit, tenths of F
            R.add("Temperature", (tf - 32.0) / 1.8, "C", 1);
            R.add("Temperature (F)", tf, "F", 1);
            break;
        }
        case 0xA:     // outside humidity
            R.add("Humidity", (((b[4] >> 4) << 8) | b[3]) / 10.0, "%", 1);
            break;
        case 0x9:     // wind gust
            R.add("Wind gust", b[3] * 1.609344, "km/h", 1);
            break;
        case 0xE:     // rain bucket tips, one click is 0.01 in (0.254 mm) on the usual collector
            R.add("Rain clicks", b[3], "", 0);
            R.add("Rain", b[3] * 0.254, "mm", 1);
            break;
        case 0x5:     // rain rate, clicks per hour (0xFF: no rain)
            if (b[3] != 0xFF) R.add("Rain rate", b[3] * 0.254, "mm/h", 1);
            break;
        case 0x6:     // solar radiation: 10 bit raw, 1.757936 W/m2 per count
            R.add("Solar radiation", (v16 >> 6) * 1.757936, "W/m2", 0);
            break;
        case 0x4:     // UV index: 10 bit raw, 50 counts per index
            R.add("UV index", (v16 >> 6) / 50.0, "", 1);
            break;
        default: break;   // supercap, solar cell volts and the unknown types: wind only
        }
        out.push_back(R);
        return;
    }
}

} // namespace ism_detail
} // namespace dect2
