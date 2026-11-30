// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Concealment of vocoder frames (voice/vocoder_fec.h): a bad frame is replaced by the last good one once, then muted; the Golay check of
// the P25 IMBE frame counts the bit errors of up to 3 flips exactly.
#include "dect2/voice/vocoder_fec.h"
#include <cstdio>
#include <cstring>
#include <random>

using namespace dect2::voicefec;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

int main() {
    std::mt19937 g(7);
    // a good frame passes untouched and becomes the last good frame
    {
        FrameConcealer c;
        char in[184], out[184];
        for (char& b : in) b = (char)(g() & 1);
        const FrameInfo fi = c.step(in, out, sizeof in, false, 0);
        CHECK(!fi.concealed && fi.gain == 1.f && !fi.repaired);
        CHECK(memcmp(in, out, sizeof in) == 0);
    }
    // a bad frame is replaced by the last good one once (falling gain), the next bad one in a row is muted
    {
        FrameConcealer c;
        char good[184], bad[184], out[184];
        for (char& b : good) b = (char)(g() & 1);
        for (char& b : bad) b = (char)(g() & 1);
        c.step(good, out, sizeof good, false, 0);
        const FrameInfo f1 = c.step(bad, out, sizeof bad, true, 9);
        CHECK(f1.concealed && f1.gain > 0.f && f1.gain < 1.f);
        CHECK(memcmp(out, good, sizeof good) == 0);
        const FrameInfo f2 = c.step(bad, out, sizeof bad, true, 9);
        CHECK(f2.concealed && f2.gain == 0.f);
        CHECK(c.concealedFrames == 2 && c.frames == 3);
        // a good frame after the mute resets the concealment
        const FrameInfo f3 = c.step(bad, out, sizeof bad, false, 0);
        CHECK(!f3.concealed && f3.gain == 1.f);
    }
    // a bad frame with no history is muted
    {
        FrameConcealer c;
        char in[184], out[184];
        for (char& b : in) b = (char)(g() & 1);
        const FrameInfo fi = c.step(in, out, sizeof in, true, 9);
        CHECK(fi.concealed && fi.gain == 0.f);
    }
    // the Golay (23,12) check of the IMBE frame: up to 3 flipped bits are counted exactly and the data comes back
    {
        for (int i = 0; i < 300; i++) {
            const uint32_t data = g() & 0xFFF;
            const uint32_t word = golay23Encode(data);
            const int e = (int)(i % 4);
            uint32_t rx = word;
            for (int k = 0; k < e; k++) {   // e distinct bit positions
                uint32_t pos;
                do pos = g() % 23; while (((rx ^ word) >> pos) & 1);
                rx ^= 1u << pos;
            }
            uint8_t rel[23];
            memset(rel, 128, sizeof rel);
            const int distinct = e;
            const Decoded d = golaySoft(rx, rel, 23);
            CHECK(d.flips == distinct);
            CHECK(d.data == data);
        }
    }
    printf("%s\n", fails ? "voice_conceal FAILED" : "voice_conceal ok");
    return fails ? 1 : 0;
}
