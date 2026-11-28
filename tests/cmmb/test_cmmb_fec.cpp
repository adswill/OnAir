// CMMB forward error correction: the RS(240,K) codes of 5.1 and Annex B, the byte interleaver of
// 5.1, the bit interleaver of 5.3 and the label mapping of 5.4.
#include "dect2/cmmb/cmmb_fec.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>

using namespace dect2::cmmb;

static int failures = 0;
#define CHECK(c, ...) do { if (!(c)) { failures++; printf("FAIL line %d: %s  ", __LINE__, #c); printf(__VA_ARGS__); printf("\n"); } } while (0)

namespace {

// The field of the standard, p(x) = x^8 + x^4 + x^3 + x^2 + 1 (0x11D), written out again here so
// that the test does not lean on the implementation it checks.
struct Gf {
    uint8_t exp[512];
    uint8_t log[256];
    Gf() {
        uint16_t x = 1;
        for (int i = 0; i < 255; i++) {
            exp[i] = (uint8_t)x;
            log[x] = (uint8_t)i;
            x <<= 1;
            if (x & 0x100) x ^= 0x11D;
        }
        for (int i = 255; i < 512; i++) exp[i] = exp[i - 255];
        log[0] = 0;
    }
    uint8_t mul(uint8_t a, uint8_t b) const { return (a && b) ? exp[log[a] + log[b]] : 0; }
};

const Gf& gf() {
    static const Gf g;
    return g;
}

// The syndromes of a codeword at the roots of the generator of the standard: alpha^1 .. alpha^(240-K).
// They vanish for every codeword of the code, so this checks the encoder against Annex B without
// using the tables of the implementation.
bool syndromesVanish(RsCode code, const uint8_t* cw) {
    const int nsym = rsParityBytes(code);
    for (int j = 0; j < nsym; j++) {
        const uint8_t x = gf().exp[1 + j];
        uint8_t v = 0;
        for (int i = 0; i < 240; i++) v = gf().mul(v, x) ^ cw[i];
        if (v) return false;
    }
    return true;
}

} // namespace

int main() {
    std::mt19937 rng(7);

    // ---- the Reed-Solomon codes of 5.1 and Annex B
    for (int ci = 0; ci < 4; ci++) {
        const RsCode code = (RsCode)ci;
        const int K = rsInfoBytes(code);
        const int nsym = 240 - K;
        std::vector<uint8_t> info((size_t)K), cw(240), back((size_t)K), fixed((size_t)K);
        int bad = 0, badSyndrome = 0, badRound = 0, badCorrect = 0, badDetect = 0;
        for (int t = 0; t < 25; t++) {
            for (auto& x : info) x = (uint8_t)(rng() & 0xff);
            rsEncode(code, info.data(), cw.data());
            if (!syndromesVanish(code, cw.data())) badSyndrome++;
            if (!rsDecode(code, cw.data(), back.data())) badRound++;
            else if (std::memcmp(info.data(), back.data(), (size_t)K) != 0) badRound++;
            // the systematic code: the information bytes come back unchanged
            if (std::memcmp(cw.data(), info.data(), (size_t)K) != 0) bad++;

            if (nsym == 0) continue;   // RS(240,240) has no parity at all
            // a codeword with errors: the decoder corrects up to (240-K)/2 of them
            {
                std::vector<uint8_t> broken = cw;
                const int nerr = nsym / 2;
                for (int e = 0; e < nerr; e++) broken[(size_t)(rng() % 240)] ^= (uint8_t)(1 + rng() % 255);
                if (!rsDecode(code, broken.data(), fixed.data())) badCorrect++;
                else if (std::memcmp(info.data(), fixed.data(), (size_t)K) != 0) badCorrect++;
            }
            // a codeword with many errors: the decoder must not accept it with the wrong information
            {
                std::vector<uint8_t> broken = cw;
                for (int e = 0; e < 60; e++) broken[(size_t)(rng() % 240)] ^= (uint8_t)(1 + rng() % 255);
                if (rsDecode(code, broken.data(), fixed.data()) &&
                    std::memcmp(info.data(), fixed.data(), (size_t)K) != 0) badDetect++;
            }
        }
        CHECK(bad == 0, "code %d: the code is not systematic", ci);
        CHECK(badSyndrome == 0, "code %d: %d codewords do not have the syndromes of Annex B", ci, badSyndrome);
        CHECK(badRound == 0, "code %d: %d codewords do not come back", ci, badRound);
        CHECK(badCorrect == 0, "code %d: %d broken codewords are not corrected", ci, badCorrect);
        CHECK(badDetect == 0, "code %d: %d broken codewords were accepted with wrong data", ci, badDetect);
    }
    // RS(240,240) has no parity: the codeword is the information and the decoder has nothing to check
    {
        std::vector<uint8_t> info(240), cw(240), back(240);
        for (auto& x : info) x = (uint8_t)(rng() & 0xff);
        rsEncode(RsCode::R240, info.data(), cw.data());
        CHECK(std::memcmp(cw.data(), info.data(), 240) == 0, "RS(240,240) is not the identity");
        CHECK(rsDecode(RsCode::R240, cw.data(), back.data()), "RS(240,240) does not decode");
        CHECK(std::memcmp(back.data(), info.data(), 240) == 0, "RS(240,240) loses the information");
    }
    // the decoder may be asked for the verdict only
    {
        std::vector<uint8_t> info(224), cw(240);
        for (auto& x : info) x = (uint8_t)(rng() & 0xff);
        rsEncode(RsCode::R224, info.data(), cw.data());
        CHECK(rsDecode(RsCode::R224, cw.data(), nullptr), "the verdict only decode fails");
        cw[7] ^= 0x40;                       // one error: the decoder still corrects it
        CHECK(rsDecode(RsCode::R224, cw.data(), nullptr), "the verdict only decode fails on a correctable word");
    }

    // ---- the byte interleaver of 5.1
    //
    // The matrix has 240 columns and MI rows. The output is read column by column: the column k
    // first, from its top row to its bottom row. So the byte at the row r and the column k of the
    // matrix comes out at the index k*MI + r, and the byte at the index r*240 + k of the row order
    // is that byte.
    for (int mi : {72, 144, 288}) {
        const size_t bytes = (size_t)mi * 240;
        std::vector<uint8_t> in(bytes), mid(bytes), out(bytes);
        for (size_t i = 0; i < bytes; i++) in[i] = (uint8_t)(i * 7 + 3);
        byteInterleave(mi, in.data(), bytes, mid.data());
        byteDeinterleave(mi, mid.data(), bytes, out.data());
        CHECK(std::memcmp(in.data(), out.data(), bytes) == 0, "the byte interleaver is not its own inverse");
        // the interleaver really moves the bytes
        int moved = 0;
        for (size_t i = 0; i < bytes; i++) if (mid[i] != in[i]) moved++;
        CHECK(moved > (int)(bytes / 2), "the byte interleaver did nothing");

        const int r = 3, k = 17;
        const uint8_t mark = 0xA5;
        std::vector<uint8_t> one(bytes, 0), moved2(bytes, 0);
        one[(size_t)r * 240 + k] = mark;
        byteInterleave(mi, one.data(), bytes, moved2.data());
        int at = -1, count = 0;
        for (size_t i = 0; i < bytes; i++) {
            if (moved2[i] == mark) { at = (int)i; count++; }
        }
        CHECK(count == 1, "the byte at (row %d, column %d) appears %d times", r, k, count);
        CHECK(at == k * mi + r, "the byte at (row %d, column %d) came out at %d, expected %d", r, k, at, k * mi + r);
        // and the de-interleaver puts it back
        byteDeinterleave(mi, moved2.data(), bytes, out.data());
        CHECK(out[(size_t)r * 240 + k] == mark, "the byte did not come back");
    }

    // ---- the bit interleaver of 5.3
    //
    // The block is 384 rows by 360 columns. The bits are written row by row and read column by
    // column: the bit i of the input is written in the row i/360 and the column i%360, and it is
    // read at the index (i%360)*384 + i/360.
    {
        const size_t rows = (size_t)bitInterleaverRows(), cols = (size_t)bitInterleaverCols();
        const size_t bits = rows * cols;
        CHECK(bits == 138240, "the bit interleaver block is %zu bits", bits);
        std::vector<uint8_t> in((bits + 7) / 8), mid((bits + 7) / 8), out((bits + 7) / 8);
        for (auto& x : in) x = (uint8_t)(rng() & 0xff);
        bitInterleave(in.data(), bits, mid.data());
        bitDeinterleave(mid.data(), bits, out.data());
        CHECK(std::memcmp(in.data(), out.data(), in.size()) == 0, "the bit interleaver is not its own inverse");

        for (size_t i : {(size_t)0, (size_t)1, (size_t)359, (size_t)360, (size_t)1000, bits - 1}) {
            std::vector<uint8_t> one((bits + 7) / 8, 0), moved2((bits + 7) / 8, 0);
            one[i >> 3] |= (uint8_t)(1u << (i & 7));
            bitInterleave(one.data(), bits, moved2.data());
            const size_t j = (i % cols) * rows + i / cols;
            int count = 0;
            for (size_t b = 0; b < bits; b++) if ((moved2[b >> 3] >> (b & 7)) & 1u) count++;
            CHECK(count == 1, "the bit %zu appears %d times", i, count);
            CHECK(((moved2[j >> 3] >> (j & 7)) & 1u) == 1u, "the bit %zu did not come out at %zu", i, j);
        }
    }

    // ---- the constellations of 5.4
    {
        // the labels and their bits: the first transmitted bit is the least significant bit of the
        // label
        for (Modulation m : {Modulation::Bpsk, Modulation::Qpsk, Modulation::Qam16}) {
            const int n = bitsPerSymbol(m);
            const int size = constellationSize(m);
            CHECK(size == (1 << n), "modulation %d: %d points for %d bits", (int)m, size, n);
            for (int label = 0; label < size; label++) {
                uint8_t bits[4] = {0, 0, 0, 0};
                bitsFromLabel(m, label, bits);
                CHECK(labelFromBits(m, bits) == label, "modulation %d: the label %d does not come back", (int)m, label);
                for (int i = 0; i < n; i++) {
                    CHECK((bits[i] & 1) == (uint8_t)((label >> i) & 1), "modulation %d: the bit %d of the label %d", (int)m, i, label);
                }
            }
        }
        // the points themselves: the mean power is one
        for (Modulation m : {Modulation::Bpsk, Modulation::Qpsk, Modulation::Qam16}) {
            const int size = constellationSize(m);
            const QamPoint* p = constellation(m);
            double power = 0;
            for (int i = 0; i < size; i++) power += (double)p[i].re * p[i].re + (double)p[i].im * p[i].im;
            CHECK(std::fabs(power / size - 1.0) < 1e-5, "modulation %d: the mean power is %f", (int)m, power / size);
        }
        // BPSK (figure 11): the bit 0 gives the point (1/sqrt2, 1/sqrt2), the bit 1 the opposite one
        {
            const QamPoint* p = constellation(Modulation::Bpsk);
            uint8_t bits[1] = {0};
            CHECK(labelFromBits(Modulation::Bpsk, bits) == 0, "BPSK: the bit 0 is not the label 0");
            CHECK(std::fabs(p[0].re - 0.70710678f) < 1e-6 && std::fabs(p[0].im - 0.70710678f) < 1e-6,
                  "BPSK: the label 0 is (%f, %f)", p[0].re, p[0].im);
            CHECK(std::fabs(p[1].re + 0.70710678f) < 1e-6 && std::fabs(p[1].im + 0.70710678f) < 1e-6,
                  "BPSK: the label 1 is (%f, %f)", p[1].re, p[1].im);
        }
        // QPSK (figure 12): the bit order is b1 b0, so b0 gives the sign of Q and b1 the sign of I
        {
            const QamPoint* p = constellation(Modulation::Qpsk);
            const float s = 0.70710678f;
            CHECK(std::fabs(p[0].re - s) < 1e-6 && std::fabs(p[0].im - s) < 1e-6, "QPSK: the label 0 is (%f, %f)", p[0].re, p[0].im);
            CHECK(std::fabs(p[1].re - s) < 1e-6 && std::fabs(p[1].im + s) < 1e-6, "QPSK: the label 1 is (%f, %f)", p[1].re, p[1].im);
            CHECK(std::fabs(p[2].re + s) < 1e-6 && std::fabs(p[2].im - s) < 1e-6, "QPSK: the label 2 is (%f, %f)", p[2].re, p[2].im);
            CHECK(std::fabs(p[3].re + s) < 1e-6 && std::fabs(p[3].im + s) < 1e-6, "QPSK: the label 3 is (%f, %f)", p[3].re, p[3].im);
        }
        // 16QAM (figure 13): the 16 points sit on the grid of +-1 and +-3 over sqrt(10)
        {
            const QamPoint* p = constellation(Modulation::Qam16);
            const float s = 0.31622777f;
            int grid = 0, distinct = 0;
            for (int i = 0; i < 16; i++) {
                const float ai = std::fabs(p[i].re) / s, aq = std::fabs(p[i].im) / s;
                if ((std::fabs(ai - 1.f) < 1e-3f || std::fabs(ai - 3.f) < 1e-3f) &&
                    (std::fabs(aq - 1.f) < 1e-3f || std::fabs(aq - 3.f) < 1e-3f)) grid++;
                for (int j = 0; j < i; j++) {
                    if (std::fabs(p[i].re - p[j].re) < 1e-6f && std::fabs(p[i].im - p[j].im) < 1e-6f) distinct++;
                }
            }
            CHECK(grid == 16, "16QAM: %d of the points are on the grid", grid);
            CHECK(distinct == 0, "16QAM: %d points are repeated", distinct);
        }
    }

    printf(failures ? "cmmb_fec: %d FAILED\n" : "cmmb_fec: all passed\n", failures);
    return failures ? 1 : 0;
}
