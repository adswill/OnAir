// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors
// MUSE control signal: encode, damage, decode.
#include "dect2/muse/muse_proto.h"
#include <cstdio>
#include <cstdlib>
using namespace dect2::muse;

int main() {
    int fails = 0;
    for (int seed = 0; seed < 200; seed++) {
        srand(seed);
        Control c;
        c.fieldPhaseY = rand() & 1; c.framePhaseY = rand() & 1; c.framePhaseC = rand() & 1;
        c.hMotion = rand() & 15; c.vMotion = rand() & 7; c.motionInfo = rand() & 7; c.still = rand() & 1;
        c.motionSensitivity = rand() & 1; c.edgeOff = rand() & 1;
        float rows[5][80];
        controlEncodeRows(controlToBits(c), rows);
        if (seed % 2) {   // one flipped bit (two samples) in a group, and one whole group destroyed
            const int g = rand() % 24, b = rand() % 8;
            rows[g / 5][16 * (g % 5) + 2 * b] = rows[g / 5][16 * (g % 5) + 2 * b] > 100 ? 16.f : 239.f;
            rows[g / 5][16 * (g % 5) + 2 * b + 1] = rows[g / 5][16 * (g % 5) + 2 * b];
            const int g2 = (g + 8) % 24;
            for (int i = 0; i < 16; i++) rows[g2 / 5][16 * (g2 % 5) + i] = (float)(rand() & 1 ? 239 : 16);
        }
        const float* rp[5] = {rows[0], rows[1], rows[2], rows[3], rows[4]};
        const Control d = controlFromBits(controlDecodeBits(rp));
        const bool ok = d.fieldPhaseY == c.fieldPhaseY && d.framePhaseY == c.framePhaseY && d.framePhaseC == c.framePhaseC && d.hMotion == c.hMotion &&
                        d.vMotion == c.vMotion && d.motionInfo == c.motionInfo && d.still == c.still && d.motionSensitivity == c.motionSensitivity && d.edgeOff == c.edgeOff;
        if (!ok) { fails++; std::printf("seed %d: control not recovered\n", seed); }
    }
    std::printf("muse control: %d failures of 200\n", fails);
    return fails ? 1 : 0;
}
