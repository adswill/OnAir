// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// SSB transmitter test: the user's limits per product (carrier leak, opposite sideband, IMD3, IMD5, IMD7), each a depth in dB under the reference (the tone, or PEP for the products).
// A row passes when the measured depth reaches its limit. A product reported only as "under -X dB" (below the measurement floor) is a lower bound of X: it passes when X reaches the limit,
// and fails otherwise because the floor cannot prove it deeper. A product that was not measured fails. A product without a limit is not checked.
// The limits are kept as one text line with the test settings: "carrier=40;opp=35;imd3=30;imd5=-;imd7=-" ("-" or nothing = no limit).
#pragma once
#include <array>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace dect2::x40 {

enum class SsbProduct : int { Carrier = 0, OppositeSideband = 1, Imd3 = 2, Imd5 = 3, Imd7 = 4 };
constexpr int kSsbProducts = 5;

struct SsbLimit { double depthDb = 0; bool set = false; };

struct SsbReading {
    bool present = false;    // the product was measured
    double depthDb = 0;      // dB under the reference (a positive number)
    bool floorOnly = false;  // reported only as under the measurement floor: depthDb is then a lower bound
};

struct SsbRowResult {
    SsbProduct product = SsbProduct::Carrier;
    bool checked = false;    // false when the product has no limit
    bool pass = false;
    double depthDb = 0;
    bool floorOnly = false;
};

inline const char* ssbProductKey(SsbProduct p) {
    switch (p) {
        case SsbProduct::Carrier: return "carrier";
        case SsbProduct::OppositeSideband: return "opp";
        case SsbProduct::Imd3: return "imd3";
        case SsbProduct::Imd5: return "imd5";
        case SsbProduct::Imd7: return "imd7";
    }
    return "";
}

inline const char* ssbProductName(SsbProduct p) {
    switch (p) {
        case SsbProduct::Carrier: return "Carrier leak";
        case SsbProduct::OppositeSideband: return "Opposite sideband";
        case SsbProduct::Imd3: return "IMD3";
        case SsbProduct::Imd5: return "IMD5";
        case SsbProduct::Imd7: return "IMD7";
    }
    return "";
}

// PASS (true) when the product is at least lim.depthDb under the reference; a missing reading fails
inline bool ssbPasses(const SsbLimit& lim, const SsbReading& rd) {
    if (!rd.present) return false;
    return rd.depthDb >= lim.depthDb;
}

// One result per product, in product order; products without a limit come back with checked = false
inline std::vector<SsbRowResult> ssbCheck(const std::array<SsbLimit, kSsbProducts>& lim, const std::array<SsbReading, kSsbProducts>& rd) {
    std::vector<SsbRowResult> out;
    for (int i = 0; i < kSsbProducts; i++) {
        SsbRowResult r;
        r.product = (SsbProduct)i;
        if (lim[i].set) {
            r.checked = true;
            r.pass = ssbPasses(lim[i], rd[i]);
            r.depthDb = rd[i].depthDb;
            r.floorOnly = rd[i].floorOnly;
        }
        out.push_back(r);
    }
    return out;
}

// "carrier=40;opp=35;imd3=30;imd5=-;imd7=-"
inline std::string ssbLimitsToText(const std::array<SsbLimit, kSsbProducts>& lim) {
    std::string s;
    for (int i = 0; i < kSsbProducts; i++) {
        if (i) s += ';';
        s += ssbProductKey((SsbProduct)i);
        s += '=';
        if (lim[i].set) {
            char b[32];
            snprintf(b, sizeof b, "%g", lim[i].depthDb);
            s += b;
        } else {
            s += '-';
        }
    }
    return s;
}

// Unknown keys, empty values, "-", and values that are not a number in (0, 150] are ignored (that product has no limit)
inline std::array<SsbLimit, kSsbProducts> ssbLimitsFromText(const std::string& s) {
    std::array<SsbLimit, kSsbProducts> out{};
    size_t pos = 0;
    while (pos <= s.size()) {
        size_t end = s.find(';', pos);
        if (end == std::string::npos) end = s.size();
        const std::string item = s.substr(pos, end - pos);
        const size_t eq = item.find('=');
        if (eq != std::string::npos) {
            const std::string key = item.substr(0, eq), val = item.substr(eq + 1);
            for (int i = 0; i < kSsbProducts; i++) {
                if (key != ssbProductKey((SsbProduct)i) || val.empty() || val == "-") continue;
                char* e = nullptr;
                const double v = std::strtod(val.c_str(), &e);
                if (e != val.c_str() && *e == 0 && v > 0 && v <= 150) out[i] = {v, true};
            }
        }
        pos = end + 1;
    }
    return out;
}

}  // namespace dect2::x40
