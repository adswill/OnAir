// CMMB (GY/T 220.1-2006) forward error correction: the RS(240,K) codes of 5.1 and Annex B, the
// byte interleaver of 5.1, the bit interleaver of 5.3 and the label mapping of 5.4.
//
// The bit order: a bit array is packed least significant bit first, so the bit i of an array is the
// bit i%8 of the byte i/8. That is the convention of the chain (5.2: the lowest bit of the first
// byte of the byte interleaver is the first bit of the LDPC input block), and the same convention
// is used here for the bit interleaver.
//
// The byte interleaver: the matrix has 240 columns and MI rows. The information bytes fill the
// columns 0..K-1 from the top row to the bottom row, the parity bytes fill the rest of their row,
// and the output is read column by column from the top row to the bottom row (5.1). The functions
// below take the matrix in row order (the MI Reed-Solomon codewords back to back) and give the
// transmitted stream:
//
//     out[k*MI + r] = in[r*240 + k]
//
// and the other way round. The caller assembles the matrix: the payload bytes into the
// information area column by column, then the Reed-Solomon parity of every row into the rest of
// that row. Only whole blocks of MI*240 bytes are moved.
#include "dect2/cmmb/cmmb_fec.h"

#include <cstring>

namespace dect2::cmmb {

namespace {

// ---------------------------------------------------------------------------------------------------
// GF(256) with the field polynomial of 5.1: p(x) = x^8 + x^4 + x^3 + x^2 + 1 (0x11D).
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
    uint8_t inv(uint8_t a) const { return exp[255 - log[a]]; }          // a != 0
    uint8_t div(uint8_t a, uint8_t b) const { return mul(a, inv(b)); }  // b != 0
};

const Gf& gf() {
    static const Gf g;
    return g;
}

// ---------------------------------------------------------------------------------------------------
// Annex B: the coefficients g_0..g_{240-K} of the four generator polynomials, in the order of the
// standard's tables (g_0 is the constant term, g_{240-K} is 1).
//
// Every one of them is the product of the consecutive roots alpha^1 .. alpha^(240-K):
// g(x) = prod_{j=0}^{240-K-1} (x - alpha^(1+j)). The tables of the standard give the coefficients,
// and the tests check the encoded codewords against that root set.
//
// The table B3 of the standard prints its row labels 0,1,2,3,4,6,7,...,49 - the label 5 is
// missing, so the labels from 6 on are one too high. The 49 printed values are the coefficients
// g_0..g_48, and they are used here in the order they are printed: in GF(256) with 0x11D they are
// exactly the product of the roots alpha^1..alpha^48, which is what the tests check. The RS(240,192)
// code has 48 parity bytes, so its generator has those 49 coefficients.
const uint8_t kGenR240[] = {1};
const uint8_t kGenR224[] = {
     79,  44,  81, 100,  49, 183,  56,  17, 232, 187, 126, 104,  31, 103,  52, 118,
      1,
};
const uint8_t kGenR192[] = {
    228, 231, 214,  81, 113, 204,  19, 169,  10, 244, 117, 219, 130,  12, 160, 151,
    195, 170, 150, 151, 251, 218, 245, 166, 149, 183, 109, 176, 148, 218,  21, 161,
    240,  25,  15,  71,  62,   5,  17,  32, 157, 194,  73, 195, 218,  14,  12, 122,
      1,
};
const uint8_t kGenR176[] = {
    106, 117,  43, 201,  70, 139,  47,  64, 127, 181,  48,  25, 230,  85,  31, 157,
    156, 123,  88,  44, 149, 223, 165,  36, 127,  46, 142, 212, 233,  71, 149,  88,
    165, 227,  80, 105,  44,  72, 147,  55,  60,  85,  70, 132, 229, 230, 217, 155,
     38, 112,  43, 174, 169, 136,  23,  60, 186,  63, 198, 205, 135, 171,  40, 159,
      1,
};

const uint8_t* generator(RsCode code) {
    switch (code) {
    case RsCode::R240: return kGenR240;
    case RsCode::R224: return kGenR224;
    case RsCode::R192: return kGenR192;
    default: return kGenR176;
    }
}

// The value of a polynomial (the coefficients in the order of the powers of x) at x.
uint8_t evalPoly(const uint8_t* c, int degree, uint8_t x, const Gf& g) {
    uint8_t v = 0;
    for (int i = degree; i >= 0; i--) v = g.mul(v, x) ^ c[i];
    return v;
}

} // namespace

// ---------------------------------------------------------------------------------------------------
// 5.1 and Annex B: the Reed-Solomon codes.
//
// The codeword is (m_0 ... m_{K-1}, p_0 ... p_{239-K}) and its polynomial is
// C(x) = x^{240-K} m(x) + r(x) with r(x) = (x^{240-K} m(x)) mod g(x), so the codeword is a multiple
// of g(x) and the syndromes vanish at the roots alpha^1 .. alpha^{240-K}.
void rsEncode(RsCode code, const uint8_t* info, uint8_t* codeword) {
    const int K = rsInfoBytes(code);
    const int nsym = 240 - K;
    std::memcpy(codeword, info, K);
    if (nsym == 0) return;                       // RS(240,240): no parity at all

    const Gf& g = gf();
    const uint8_t* gen = generator(code);
    // d[i] holds the coefficient of x^(239-i): the message in the first K slots, the remainder
    // below. The division is the synthetic one: the divisor in the reversed order, g[nsym] first.
    uint8_t d[240];
    std::memset(d, 0, sizeof d);
    std::memcpy(d, info, K);
    for (int i = 0; i < K; i++) {
        const uint8_t c = d[i];
        if (!c) continue;
        for (int j = 0; j <= nsym; j++) d[i + j] ^= g.mul(gen[nsym - j], c);
    }
    std::memcpy(codeword + K, d + K, (size_t)nsym);
}

// 5.1: the syndromes and a Berlekamp-Massey decoder with a Chien search and Forney's formula.
// Returns false when the word cannot be brought back to a valid codeword.
bool rsDecode(RsCode code, const uint8_t* codeword, uint8_t* info) {
    const int K = rsInfoBytes(code);
    const int nsym = 240 - K;
    uint8_t cw[240];
    std::memcpy(cw, codeword, 240);
    if (nsym == 0) {                             // RS(240,240): nothing to check
        if (info) std::memcpy(info, cw, (size_t)K);
        return true;
    }

    const Gf& g = gf();
    // S_j = C(alpha^(1+j)) for j = 0..nsym-1. The first byte of the codeword is the highest
    // coefficient, so the Horner rule runs over the codeword in order.
    uint8_t s[64];
    bool clean = true;
    for (int j = 0; j < nsym; j++) {
        const uint8_t x = g.exp[1 + j];
        uint8_t v = 0;
        for (int i = 0; i < 240; i++) v = g.mul(v, x) ^ cw[i];
        s[j] = v;
        if (v) clean = false;
    }
    if (clean) {
        if (info) std::memcpy(info, cw, (size_t)K);
        return true;
    }

    // Berlekamp-Massey: the error locator lambda(x) = prod (1 - X_i x).
    uint8_t lambda[130] = {1}, prev[130] = {1}, next[130];
    int L = 0, shift = 1;
    uint8_t delta = 1;
    for (int n = 0; n < nsym; n++) {
        uint8_t d = s[n];
        for (int i = 1; i <= L; i++) d ^= g.mul(lambda[i], s[n - i]);
        if (d == 0) {
            shift++;
            continue;
        }
        const uint8_t scale = g.div(d, delta);
        std::memcpy(next, lambda, sizeof next);
        for (int i = 0; i + shift < (int)sizeof lambda; i++)
            if (prev[i]) next[i + shift] ^= g.mul(scale, prev[i]);
        if (2 * L <= n) {
            std::memcpy(prev, lambda, sizeof prev);
            std::memcpy(lambda, next, sizeof lambda);
            L = n + 1 - L;
            delta = d;
            shift = 1;
        } else {
            std::memcpy(lambda, next, sizeof lambda);
            shift++;
        }
    }
    if (2 * L > nsym) return false;              // more errors than the code can correct

    // The error evaluator omega(x) = (S(x) lambda(x)) mod x^nsym.
    uint8_t omega[65] = {0};
    for (int i = 0; i <= L; i++) {
        if (!lambda[i]) continue;
        for (int j = 0; i + j < nsym; j++) omega[i + j] ^= g.mul(lambda[i], s[j]);
    }

    // Chien search: the root lambda(alpha^-u) = 0 is an error at the power u, which is the codeword
    // symbol 239-u. Forney: e = omega(x) / lambda'(x) at x = alpha^-u.
    int found = 0;
    for (int u = 0; u < 240; u++) {
        const uint8_t xinv = g.exp[(255 - (u % 255)) % 255];
        if (evalPoly(lambda, L, xinv, g)) continue;
        found++;
        uint8_t dv = 0;                          // lambda'(x): only the odd powers survive in GF(2)
        const uint8_t x2 = g.mul(xinv, xinv);
        for (int k = (L & 1) ? L : L - 1; k >= 1; k -= 2) dv = g.mul(dv, x2) ^ lambda[k];
        if (!dv) return false;
        const uint8_t e = g.div(evalPoly(omega, L - 1, xinv, g), dv);
        cw[239 - u] ^= e;
    }
    if (found != L) return false;                // the locator and the roots disagree

    // The corrected word has to be a codeword.
    for (int j = 0; j < nsym; j++) {
        const uint8_t x = g.exp[1 + j];
        uint8_t v = 0;
        for (int i = 0; i < 240; i++) v = g.mul(v, x) ^ cw[i];
        if (v) return false;
    }
    if (info) std::memcpy(info, cw, (size_t)K);
    return true;
}

// ---------------------------------------------------------------------------------------------------
// 5.1: the byte interleaver, 240 columns and MI rows.
void byteInterleave(int mi, const uint8_t* in, size_t bytes, uint8_t* out) {
    if (mi <= 0) return;
    const size_t block = (size_t)mi * 240;
    for (size_t base = 0; base + block <= bytes; base += block) {
        for (int k = 0; k < 240; k++) {
            const uint8_t* src = in + base + (size_t)k;
            uint8_t* dst = out + base + (size_t)k * mi;
            for (int r = 0; r < mi; r++) dst[r] = src[(size_t)r * 240];
        }
    }
}

void byteDeinterleave(int mi, const uint8_t* in, size_t bytes, uint8_t* out) {
    if (mi <= 0) return;
    const size_t block = (size_t)mi * 240;
    for (size_t base = 0; base + block <= bytes; base += block) {
        for (int k = 0; k < 240; k++) {
            const uint8_t* src = in + base + (size_t)k * mi;
            uint8_t* dst = out + base + (size_t)k;
            for (int r = 0; r < mi; r++) dst[(size_t)r * 240] = src[r];
        }
    }
}

// ---------------------------------------------------------------------------------------------------
// 5.3: the bit interleaver, 384 rows by 360 columns. The bits are written row by row and read
// column by column.
void bitInterleave(const uint8_t* in, size_t bits, uint8_t* out) {
    const size_t rows = (size_t)bitInterleaverRows();
    const size_t cols = (size_t)bitInterleaverCols();
    std::memset(out, 0, (bits + 7) / 8);
    for (size_t i = 0; i < bits; i++) {
        if (!((in[i >> 3] >> (i & 7)) & 1u)) continue;
        const size_t row = i / cols, col = i % cols;
        const size_t j = col * rows + row;
        out[j >> 3] |= (uint8_t)(1u << (j & 7));
    }
}

void bitDeinterleave(const uint8_t* in, size_t bits, uint8_t* out) {
    const size_t rows = (size_t)bitInterleaverRows();
    const size_t cols = (size_t)bitInterleaverCols();
    std::memset(out, 0, (bits + 7) / 8);
    for (size_t i = 0; i < bits; i++) {
        const size_t row = i / cols, col = i % cols;
        const size_t j = col * rows + row;
        if (!((in[j >> 3] >> (j & 7)) & 1u)) continue;
        out[i >> 3] |= (uint8_t)(1u << (i & 7));
    }
}

// ---------------------------------------------------------------------------------------------------
// 5.4: the label of a symbol and its bits. The first transmitted bit is the least significant bit
// of the label; the points themselves are in cmmb_defs.cpp.
int labelFromBits(Modulation m, const uint8_t* bits) {
    const int n = bitsPerSymbol(m);
    int label = 0;
    for (int i = 0; i < n; i++) label |= (bits[i] & 1) << i;
    return label;
}

void bitsFromLabel(Modulation m, int label, uint8_t* bits) {
    const int n = bitsPerSymbol(m);
    for (int i = 0; i < n; i++) bits[i] = (uint8_t)((label >> i) & 1);
}

} // namespace dect2::cmmb
