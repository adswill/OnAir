// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Frame concealment before the codec (core/src/voice/vocoder_fec.cpp): a frame with uncorrectable errors repeats the last good frame once,
// then is muted until a good frame comes back. A good frame passes through untouched. Never invents speech.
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
    return fails ? 1 : 0;
}
