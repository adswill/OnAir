// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Frame concealment before the codec (core/src/voice/vocoder_fec.cpp): a frame with uncorrectable errors repeats the last good frame once,
// then is muted until a good frame comes back. A good frame passes through untouched. Never invents speech.
// Concealment of vocoder frames (voice/vocoder_fec.h): a bad frame is replaced by the last good one once, then muted; the Golay check of
// the P25 IMBE frame counts the bit errors of up to 3 flips exactly.
#include "dect2/voice/vocoder_fec.h"
#include <cstdio>
#include <cstring>
#include <random>

using namespace dect2::voicefec;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

static uint32_t mask1(uint32_t d0) {   // the AMBE whitening of C1 (same recurrence as the codec)
    unsigned pr = (16u * d0) & 0xFFFF; uint32_t m = 0;
    for (int k = 1; k <= 23; k++) { pr = (173u * pr + 13849u) & 0xFFFF; if (pr >> 15) m |= 1u << (23 - k); }
    return m;
}

// A clean vocoder frame: both code words are valid as received.
static void makeGood(std::mt19937& g, char fr[4][24]) {
    memset(fr, 0, 4 * 24);
    const uint32_t d0 = g() & 0xFFF, d1 = g() & 0xFFF;
    const uint32_t w0 = golay24Encode(d0), w1 = golay23Encode(d1) ^ mask1(d0);
    for (int j = 0; j < 24; j++) fr[0][j] = (w0 >> j) & 1;
    for (int j = 0; j < 23; j++) fr[1][j] = (w1 >> j) & 1;
}

// A frame with 4 bits of C0 flipped. The extended Golay code has minimum distance 8, so every code word is at least 4 bits away from
// this one: the decoder cannot make it clean, and the protector must call it uncorrectable.
static void makeBad(const char good[4][24], char fr[4][24]) {
    memcpy(fr, good, 4 * 24);
    for (int j = 0; j < 4; j++) fr[0][j] ^= 1;
}

static bool same(const char a[4][24], const char b[4][24]) { return memcmp(a, b, 4 * 24) == 0; }

int main() {
    std::mt19937 g(4949);
    AmbeProtector p;
    char good1[4][24], good2[4][24], bad[4][24], out[4][24], lastOut[4][24];

    // good frame: untouched, full gain, not concealed
    makeGood(g, good1);
    FrameInfo fi = p.processHard(good1, out);
    CHECK(!fi.concealed);
    CHECK(fi.gain == 1.f);
    CHECK(same(out, good1));
    memcpy(lastOut, out, sizeof(out));

    // bad, bad, bad, then good: repeat, mute, mute, resume
    makeBad(good1, bad);
    fi = p.processHard(bad, out);
    CHECK(fi.concealed);
    CHECK(fi.gain == 1.f);                  // the one repeat
    CHECK(same(out, lastOut));              // it is the last good frame

    fi = p.processHard(bad, out);
    CHECK(fi.concealed);
    CHECK(fi.gain == 0.f);                  // muted
    fi = p.processHard(bad, out);
    CHECK(fi.concealed);
    CHECK(fi.gain == 0.f);                  // still muted

    makeGood(g, good2);
    fi = p.processHard(good2, out);
    CHECK(!fi.concealed);
    CHECK(fi.gain == 1.f);                  // resumes
    CHECK(same(out, good2));                // and passes untouched

    // a new run of bad frames counts from one again: one repeat, then mute
    fi = p.processHard(bad, out);
    CHECK(fi.concealed && fi.gain == 1.f && same(out, good2));
    fi = p.processHard(bad, out);
    CHECK(fi.concealed && fi.gain == 0.f);

    printf("%s\n", fails ? "FAILED" : "voice_conceal OK");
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
