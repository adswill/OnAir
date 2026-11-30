// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// DAB FM announcement support and switching (FIG 0/27, 0/28) and FIC re-direction (FIG 0/31), read from the FIG data field: f[0] is the FIG
// header byte (the extension), the records follow it. The layouts are those of the existing FIG analyser (dab_fig_0b.cpp, EN 300 401 clauses
// 8.1.11.2.1, 8.1.11.2.2 and 8.1.12). A record cut short by the end of the field is dropped whole.
#pragma once
#include "dab_tel.h"
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace dect2 {

// FIG 0/27: repeated records of SId (16 bits), one byte (4 bits Rfu, 4 bits number of PI codes N), N PI codes (16 bits each)
inline std::vector<std::pair<uint32_t, DabFmSupport>> parseFmSupport(const uint8_t* f, size_t n) {
    std::vector<std::pair<uint32_t, DabFmSupport>> out;
    size_t i = 1;
    while (i + 3 <= n) {
        const uint32_t sid = ((uint32_t)f[i] << 8) | f[i + 1];
        const size_t count = f[i + 2] & 15;
        if (i + 3 + 2 * count > n) break;
        DabFmSupport s;
        for (size_t k = 0; k < count; k++) s.pi.push_back(((int)f[i + 3 + 2 * k] << 8) | f[i + 4 + 2 * k]);
        out.push_back({sid, s});
        i += 3 + 2 * count;
    }
    return out;
}

// FIG 0/28: repeated records of cluster Id (8 bits), new flag (1), Rfa (1), region Id (6), PI code (16)
inline std::vector<DabFmSwitch> parseFmSwitch(const uint8_t* f, size_t n) {
    std::vector<DabFmSwitch> out;
    for (size_t i = 1; i + 4 <= n; i += 4) {
        DabFmSwitch w;
        w.cluster = f[i];
        w.newFlag = (f[i + 1] >> 7) & 1;
        w.region = f[i + 1] & 0x3F;
        w.pi = ((int)f[i + 2] << 8) | f[i + 3];
        out.push_back(w);
    }
    return out;
}

// FIG 0/31: the header byte and six flag bytes, so exactly 7 bytes. False for any other length.
inline bool parseFicRedirect(const uint8_t* f, size_t n, DabFicRedirect& out) {
    if (n != 7) return false;
    out.type0 = ((uint32_t)f[1] << 24) | ((uint32_t)f[2] << 16) | ((uint32_t)f[3] << 8) | f[4];
    out.type1 = f[5];
    out.type2 = f[6];
    return true;
}

} // namespace dect2
