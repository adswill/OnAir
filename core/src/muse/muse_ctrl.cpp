// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors
// Parts adapted from museld, GPL-3.0-or-later, Copyright 2024-2026 Staffan Ulfberg (control signal layout, Hamming(8,4) parity matrix, majority vote).
#include "dect2/muse/muse_proto.h"
#include <algorithm>

namespace dect2::muse {

namespace {
constexpr int kHam[4][8] = {{1, 1, 1, 0, 1, 0, 0, 0}, {0, 1, 1, 1, 0, 1, 0, 0}, {1, 1, 0, 1, 0, 0, 1, 0}, {1, 0, 1, 1, 0, 0, 0, 1}};
}

std::array<uint8_t, 8> hammingEncode(const std::array<uint8_t, 4>& d) {
    std::array<uint8_t, 8> o{};
    for (int i = 0; i < 4; i++) o[i] = d[i] & 1;
    for (int r = 0; r < 4; r++) { int s = 0; for (int j = 0; j < 4; j++) s += kHam[r][j] * o[j]; o[4 + r] = (uint8_t)(s & 1); }
    return o;
}

std::array<int, 32> controlDecodeBits(const float* const rows[5]) {
    struct G { std::array<int, 4> v; bool ok; };
    G groups[25];
    for (int r = 0; r < 5; r++)
        for (int k = 0; k < 5; k++) {
            int bits[8];
            for (int b = 0; b < 8; b++) {
                const float a = std::clamp(rows[r][16 * k + 2 * b], 0.f, 255.f), c = std::clamp(rows[r][16 * k + 2 * b + 1], 0.f, 255.f);
                bits[b] = (a + c > 256.f) ? 1 : 0;
            }
            int syn[4];
            bool zero = true;
            for (int i = 0; i < 4; i++) { int s = 0; for (int j = 0; j < 8; j++) s += kHam[i][j] * bits[j]; syn[i] = s & 1; zero = zero && !syn[i]; }
            bool ok = zero;
            if (!zero)
                for (int col = 0; col < 8 && !ok; col++) {
                    bool m = true;
                    for (int i = 0; i < 4; i++) m = m && kHam[i][col] == syn[i];
                    if (m) { bits[col] ^= 1; ok = true; }
                }
            groups[r * 5 + k] = {{bits[0], bits[1], bits[2], bits[3]}, ok};
        }
    std::array<int, 32> out;
    out.fill(-1);
    for (int g = 0; g < 8; g++) {
        const G* c[3] = {&groups[g], &groups[g + 8], &groups[g + 16]};
        int pick = -1;
        for (int i = 0; i < 3 && pick < 0; i++) {
            if (!c[i]->ok) continue;
            int n = 0;
            for (int j = 0; j < 3; j++) n += c[j]->ok && c[j]->v == c[i]->v;
            if (n >= 2 || (n == 1 && !(c[(i + 1) % 3]->ok && c[(i + 2) % 3]->ok))) pick = i;   // a majority, or the only copy that survived
        }
        if (pick >= 0) for (int b = 0; b < 4; b++) out[4 * g + b] = c[pick]->v[b];
    }
    return out;
}

void controlEncodeRows(const std::array<uint8_t, 32>& bits, float rows[5][80]) {
    for (int g = 0; g < 25; g++) {
        const int j = g % 8;
        std::array<uint8_t, 4> d{};
        if (g < 24) for (int b = 0; b < 4; b++) d[b] = bits[4 * j + b];
        const auto e = hammingEncode(d);
        for (int b = 0; b < 8; b++) {
            const float v = e[b] ? 239.f : 16.f;
            rows[g / 5][16 * (g % 5) + 2 * b] = v;
            rows[g / 5][16 * (g % 5) + 2 * b + 1] = v;
        }
    }
}

namespace {
std::optional<int> bitAt(const std::array<int, 32>& b, int i) { return b[i] < 0 ? std::nullopt : std::optional<int>(b[i]); }
std::optional<int> valueAt(const std::array<int, 32>& b, int i, int n) {
    int v = 0;
    for (int k = 0; k < n; k++) { if (b[i + k] < 0) return std::nullopt; v |= b[i + k] << k; }
    return v;
}
}

Control controlFromBits(const std::array<int, 32>& b) {
    Control c;
    c.fieldPhaseY = bitAt(b, 0);
    c.hMotion = valueAt(b, 1, 4);
    c.vMotion = valueAt(b, 5, 3);
    c.framePhaseY = bitAt(b, 8);
    c.framePhaseC = bitAt(b, 9);
    c.motionSensitivity = bitAt(b, 13);
    c.edgeOff = bitAt(b, 14);
    c.motionInfo = valueAt(b, 15, 3);
    c.still = bitAt(b, 23);
    return c;
}

std::array<uint8_t, 32> controlToBits(const Control& c) {
    std::array<uint8_t, 32> b{};
    auto put = [&](int at, int n, const std::optional<int>& v) { for (int k = 0; k < n; k++) b[at + k] = (uint8_t)(((v ? *v : 0) >> k) & 1); };
    put(0, 1, c.fieldPhaseY); put(1, 4, c.hMotion); put(5, 3, c.vMotion); put(8, 1, c.framePhaseY); put(9, 1, c.framePhaseC);
    put(13, 1, c.motionSensitivity); put(14, 1, c.edgeOff); put(15, 3, c.motionInfo); put(23, 1, c.still);
    return b;
}

} // namespace dect2::muse
