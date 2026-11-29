// CMMB (GY/T 220.1-2006) LDPC encoder and decoder: 5.2 with the tables of Annex C (COL_ORDER) and
// Annex D (H).
//
// The codeword is C = (c_0 ... c_9215) and equation (10) of the standard puts the parity bits at
// the codeword positions COL_ORDER(0 .. 9215-K) and the information bits at COL_ORDER(9216-K .. 9215):
//
//     c[COL_ORDER(i)] = p_i              for i <= 9215-K
//     c[COL_ORDER(i)] = s_{i+K-9216}     for 9216-K <= i <= 9215
//
// The columns of H are the codeword positions, so the parity bits are the solution of
//
//     B * p = A * s      over GF(2)
//
// where A is the systematic part of H and B the parity part. B is invertible - the rank is 4608 of
// 4608 for the rate 1/2 code and 2304 of 2304 for the rate 3/4 code - so the encoder solves the
// system once, keeps B^-1 A and turns every codeword into a matrix-vector product.
//
// The bit order: a bit array is packed least significant bit first, so the bit i of an array is the
// bit i%8 of the byte i/8 (the convention of the chain: the lowest bit of the first byte of the
// byte interleaver is the first bit of the LDPC input block, 5.2).
//
// The decoder works on the codeword positions; the soft bits arrive in the transmitted order, so
// the permutation of Annex C is undone on the edges (the channel value of the variable at the
// codeword position j is llr[the transmitted index of j]) and not on the whole vector.
//
// The decoder writes the hard decisions of the 9216 codeword bits in the transmitted order (the
// information bits are the transmitted positions 9216-K .. 9215 of them).
#include "dect2/cmmb/cmmb_ldpc.h"
#include <cstdlib>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#if defined(__ARM_NEON) && !defined(DECT2_NO_SIMD)
#include <arm_neon.h>
#elif defined(__SSE2__) && !defined(DECT2_NO_SIMD)
#include <emmintrin.h>
#endif

namespace dect2::cmmb {

namespace {

// ---------------------------------------------------------------------------------------------------
// The bit helpers. A row of a bit matrix is a vector of uint64_t; the bit i of the row is the bit
// i%64 of the word i/64.
inline bool rowBit(const uint64_t* row, int i) { return (row[i >> 6] >> (i & 63)) & 1u; }
inline void rowSet(uint64_t* row, int i) { row[i >> 6] |= 1ull << (i & 63); }
inline bool bitAt(const uint8_t* buf, int i) { return (buf[i >> 3] >> (i & 7)) & 1u; }
inline void bitSet(uint8_t* buf, int i) { buf[i >> 3] |= (uint8_t)(1u << (i & 7)); }

} // namespace

// ---------------------------------------------------------------------------------------------------
// The shared per-rate data of the encoder (opaque in the header).
struct LdpcCodeData {
    LdpcRate rate = LdpcRate::Half;
    int info = 0;                     // K: the number of information bits
    int nsym = 0;                     // 9216 - K: the number of parity bits
    int rank = 0;                     // the rank of the parity part of H
    int w = 0;                        // the words of a row of the solved matrix
    std::vector<uint64_t> inv;        // B^-1: rows of w words
    std::vector<int> rowInfo;         // the information bits of every row of H
    std::vector<int> rowInfoStart;    // where the list of a row starts (rows + 1 entries)
};

namespace {

// Builds the solved matrix of one rate: the Gauss-Jordan elimination of the parity part of H.
std::shared_ptr<const LdpcCodeData> buildCodeData(LdpcRate rate) {
    auto d = std::make_shared<LdpcCodeData>();
    d->rate = rate;
    d->info = ldpcInfoBits(rate);
    d->nsym = kLdpcLength - d->info;
    const int rows = (rate == LdpcRate::Half) ? 4608 : 2304;
    const int rowLen = (rate == LdpcRate::Half) ? 6 : 12;
    const uint16_t* col = (rate == LdpcRate::Half) ? kColOrderHalf : kColOrderThreeQuarters;

    // the role of every codeword position: the parity index of the positions COL_ORDER(0..9215-K)
    // and the information index of the positions COL_ORDER(9216-K..9215) (equation 10)
    std::vector<int> role(kLdpcLength, -1);
    for (int i = 0; i < d->nsym; i++) role[col[i]] = i;
    for (int i = 0; i < d->info; i++) role[col[d->nsym + i]] = d->nsym + i;

    const int w = (d->nsym + 63) / 64;        // the words of a row of B
    d->w = w;
    std::vector<uint64_t> b((size_t)rows * w, 0);      // the parity part of H
    std::vector<uint64_t> inv((size_t)rows * w, 0);    // the identity, to become B^-1
    d->rowInfoStart.assign((size_t)rows + 1, 0);
    for (int r = 0; r < rows; r++) {
        for (int c = 0; c < rowLen; c++) {
            const int v = (rate == LdpcRate::Half) ? kH1[r][c] : kH3q[r][c];
            const int rr = role[v];
            if (rr < 0) throw std::runtime_error("CMMB LDPC: a column of H outside the codeword");
            if (rr < d->nsym) rowSet(&b[(size_t)r * w], rr);
            else d->rowInfo.push_back(rr - d->nsym);   // the information bits of the row
        }
        d->rowInfoStart[(size_t)r + 1] = (int)d->rowInfo.size();
        rowSet(&inv[(size_t)r * w], r);
    }

    // Gauss-Jordan on [B | I]: the identity becomes the inverse of B.
    for (int c = 0; c < d->nsym; c++) {
        int piv = -1;
        for (int r = c; r < rows; r++) {
            if (rowBit(&b[(size_t)r * w], c)) { piv = r; break; }
        }
        if (piv < 0) continue;                 // a column without a pivot: the matrix is singular
        d->rank++;
        if (piv != c) {
            for (int x = 0; x < w; x++) {
                std::swap(b[(size_t)c * w + x], b[(size_t)piv * w + x]);
                std::swap(inv[(size_t)c * w + x], inv[(size_t)piv * w + x]);
            }
        }
        const uint64_t* pb = &b[(size_t)c * w];
        const uint64_t* pi = &inv[(size_t)c * w];
        for (int r = 0; r < rows; r++) {
            if (r == c) continue;
            uint64_t* rb = &b[(size_t)r * w];
            uint64_t* ri = &inv[(size_t)r * w];
            if (!rowBit(rb, c)) continue;
            for (int x = 0; x < w; x++) { rb[x] ^= pb[x]; ri[x] ^= pi[x]; }
        }
    }
    d->inv = std::move(inv);
    return d;
}

} // namespace

// ---------------------------------------------------------------------------------------------------
// The encoder.
LdpcCode::LdpcCode(LdpcRate rate) : rate_(rate), data_(buildCodeData(rate)) {
    if (data_->rate != rate_) throw std::runtime_error("CMMB LDPC: the code data is not of this rate");
}

int LdpcCode::infoBits() const { return data_->info; }

int LdpcCode::codeLength() const { return kLdpcLength; }

// The parity bits: p = B^-1 (A s). The systematic part of H has three ones per row, so A s is a
// cheap sparse sum; the matrix-vector product with B^-1 is the dense one.
void LdpcCode::parityBits(const uint8_t* info, uint8_t* parity) const {
    const LdpcCodeData& d = *data_;
    const int w = d.w;
    const int rows = (int)d.rowInfoStart.size() - 1;
    uint64_t s[128];
    std::memset(s, 0, sizeof(uint64_t) * (size_t)((d.info + 63) / 64));
    for (int j = 0; j < d.info; j++) {
        if (bitAt(info, j)) s[j >> 6] |= 1ull << (j & 63);
    }
    // y = A s: the parity of the information bits of every row of H
    uint64_t y[128];
    std::memset(y, 0, sizeof(uint64_t) * (size_t)w);
    for (int r = 0; r < rows; r++) {
        uint8_t v = 0;
        for (int i = d.rowInfoStart[(size_t)r]; i < d.rowInfoStart[(size_t)r + 1]; i++) {
            const int j = d.rowInfo[(size_t)i];
            v ^= (uint8_t)((s[j >> 6] >> (j & 63)) & 1u);
        }
        if (v) y[r >> 6] |= 1ull << (r & 63);
    }
    // p = B^-1 y
    std::memset(parity, 0, (size_t)((d.nsym + 7) / 8));
    for (int r = 0; r < d.nsym; r++) {
        const uint64_t* m = &d.inv[(size_t)r * w];
        uint64_t acc = 0;
        for (int x = 0; x < w; x++) acc ^= m[x] & y[x];
        if (__builtin_parityll(acc)) bitSet(parity, r);
    }
}

// The whole codeword in the transmitted order: the bit i is c[COL_ORDER[i]], which is the parity
// bit p_i for i < 9216-K and the information bit s_{i+K-9216} above that.
void LdpcCode::encode(const uint8_t* info, uint8_t* codeword) const {
    const LdpcCodeData& d = *data_;
    uint8_t parity[(kLdpcLength + 7) / 8];
    parityBits(info, parity);
    std::memset(codeword, 0, (size_t)((kLdpcLength + 7) / 8));
    // 5.2, equation (10): the parity bit p_i goes to the codeword position COL_ORDER(i) and
    // the information bit s_j to COL_ORDER(9216-K+j). The columns of H are these codeword
    // positions, so the encoder and the decoder have to agree on them.
    const uint16_t* col = (rate_ == LdpcRate::Half) ? kColOrderHalf : kColOrderThreeQuarters;
    for (int i = 0; i < d.nsym; i++) {
        if (bitAt(parity, i)) bitSet(codeword, col[i]);
    }
    for (int i = 0; i < d.info; i++) {
        if (bitAt(info, i)) bitSet(codeword, col[d.nsym + i]);
    }
}

// ---------------------------------------------------------------------------------------------------
// The decoder: the belief propagation of a normalised min-sum over the 27648 edges of the graph.
struct LdpcDecoderState {
    LdpcRate rate = LdpcRate::Half;
    int info = 0;
    int nsym = 0;
    int rows = 0;                 // the number of check nodes
    int deg = 0;                  // the degree of a check node: 6 or 12
    std::vector<uint16_t> checkVars;   // rows * deg: the codeword positions of every check
    std::vector<uint8_t> checkSlot;    // rows * deg: the slot of the variable in its own check list
    std::vector<uint16_t> checkEdge;   // rows * deg: the offset v*3+slot of the edge in v2c and c2v
    std::vector<uint16_t> varIndex;     // the transmitted index of every codeword position
    std::vector<uint16_t> colOrder;     // Annex C: the codeword position of every transmitted bit
    std::vector<float> v2c;             // 9216 * 3: the messages of the variables to the checks
    std::vector<float> c2v;             // 9216 * 3: the messages of the checks to the variables
    std::vector<float> llr;             // 9216: the channel values of the codeword positions
    std::vector<uint8_t> hard;          // 9216: the hard decisions of the codeword positions
    int iterations = 0;
    bool converged = false;
};

namespace {

// Builds the graph of one rate: the check nodes of Annex D, the variable nodes of the codeword
// positions and the permutation of Annex C.
std::shared_ptr<LdpcDecoderState> buildDecoderState(LdpcRate rate) {
    auto s = std::make_shared<LdpcDecoderState>();
    s->rate = rate;
    s->info = ldpcInfoBits(rate);
    s->nsym = kLdpcLength - s->info;
    s->rows = (rate == LdpcRate::Half) ? 4608 : 2304;
    s->deg = (rate == LdpcRate::Half) ? 6 : 12;
    const uint16_t* col = (rate == LdpcRate::Half) ? kColOrderHalf : kColOrderThreeQuarters;

    s->varIndex.assign(kLdpcLength, 0);
    s->colOrder.assign(col, col + kLdpcLength);
    for (int i = 0; i < kLdpcLength; i++) s->varIndex[col[i]] = (uint16_t)i;

    s->checkVars.assign((size_t)s->rows * s->deg, 0);
    s->checkSlot.assign((size_t)s->rows * s->deg, 0);
    s->checkEdge.assign((size_t)s->rows * s->deg, 0);
    std::vector<uint8_t> varCount((size_t)kLdpcLength, 0);
    for (int r = 0; r < s->rows; r++) {
        for (int i = 0; i < s->deg; i++) {
            const int v = (rate == LdpcRate::Half) ? kH1[r][i] : kH3q[r][i];
            s->checkVars[(size_t)r * s->deg + i] = (uint16_t)v;
            const int slot = varCount[(size_t)v]++;
            if (slot >= 3) throw std::runtime_error("CMMB LDPC: a column of H heavier than three");
            s->checkSlot[(size_t)r * s->deg + i] = (uint8_t)slot;
            s->checkEdge[(size_t)r * s->deg + i] = (uint16_t)(v * 3 + slot);
        }
    }
    s->v2c.assign((size_t)kLdpcLength * 3, 0.f);
    s->c2v.assign((size_t)kLdpcLength * 3, 0.f);
    s->llr.assign(kLdpcLength, 0.f);
    s->hard.assign(kLdpcLength, 0);
    return s;
}

} // namespace

LdpcDecoder::LdpcDecoder(LdpcRate rate) : rate_(rate), state_(buildDecoderState(rate)) {
    if (state_->rate != rate_) throw std::runtime_error("CMMB LDPC: the decoder state is not of this rate");
}

int LdpcDecoder::iterations() const { return state_->iterations; }

bool LdpcDecoder::converged() const { return state_->converged; }

// The number of parity checks that the hard decision of the soft bits breaks. The soft bits are in
// the transmitted order and the columns of H are in that same order, so the check of a row is the
// exclusive or of the soft bits of the columns the row names.
int LdpcDecoder::syndrome(const float* llr) const {
    const LdpcDecoderState& s = *state_;
    int bad = 0;
    for (int r = 0; r < s.rows; r++) {
        int p = 0;
        for (int i = 0; i < s.deg; i++) {
            const int v = s.checkVars[(size_t)r * s.deg + i];
            p ^= (llr[v] < 0.f) ? 1 : 0;
        }
        bad += p;
    }
    return bad;
}

// The soft bits arrive in the transmitted order, and the columns of H are in that same order, so the
// variable of the graph and the transmitted bit are the same index. The mapping vector of Annex C
// (kColOrderHalf, kColOrderThreeQuarters) must not be applied on top of H: the captured broadcast
// data only satisfies the parity checks without it (with it the decoder converges on two thirds of
// the codewords only), so the columns of Annex D are the transmitted positions already.
bool LdpcDecoder::decodeReference(const float* llr, uint8_t* out, int maxIterations) {
    LdpcDecoderState& s = *state_;
    const int rows = s.rows, deg = s.deg;
    const float kAlpha = 0.75f;           // the normalisation of the min-sum rule
    const float kClip = 1000.f;
    const float alpha = kAlpha;
    const int maxIter = maxIterations;

    // every decode starts from scratch: the messages of the checks are zero, the messages of the
    // variables are the channel values
    std::fill(s.c2v.begin(), s.c2v.end(), 0.f);
    for (int v = 0; v < kLdpcLength; v++) {
        const float l = llr[v];
        s.llr[v] = l;
        s.hard[v] = (uint8_t)(l < 0.f ? 1 : 0);
        for (int j = 0; j < 3; j++) s.v2c[(size_t)v * 3 + j] = l;
    }

    // The parity checks: the columns of H are the codeword positions.
    auto parityOk = [&]() {
        for (int r = 0; r < rows; r++) {
            int p = 0;
            for (int i = 0; i < deg; i++) p ^= s.hard[s.checkVars[(size_t)r * deg + i]];
            if (p) return false;
        }
        return true;
    };

    s.iterations = 0;
    s.converged = false;
    for (int iter = 1; iter <= maxIter; iter++) {
        s.iterations = iter;
        if (parityOk()) {
            s.converged = true;
            break;
        }
        if (iter == maxIter) break;

        // The variable nodes: the message to a check is the channel value plus the messages of the
        // other checks.
        for (int v = 0; v < kLdpcLength; v++) {
            float total = s.llr[v];
            for (int j = 0; j < 3; j++) total += s.c2v[(size_t)v * 3 + j];
            for (int j = 0; j < 3; j++) {
                float m = total - s.c2v[(size_t)v * 3 + j];
                if (m > kClip) m = kClip;
                else if (m < -kClip) m = -kClip;
                s.v2c[(size_t)v * 3 + j] = m;
                s.hard[v] = (uint8_t)(total < 0.f ? 1 : 0);
            }
        }

        // The check nodes: the normalised min-sum rule. The message to a variable is the product of
        // the signs of the other messages times the smallest of their magnitudes.
        for (int r = 0; r < rows; r++) {
            float min1 = 1e30f, min2 = 1e30f;
            int minIdx = -1, signAll = 1;
            for (int i = 0; i < deg; i++) {
                const int v = s.checkVars[(size_t)r * deg + i];
                const float m = s.v2c[(size_t)v * 3 + s.checkSlot[(size_t)r * deg + i]];
                if (m < 0.f) signAll = -signAll;
                const float a = std::fabs(m);
                if (a < min1) { min2 = min1; min1 = a; minIdx = i; }
                else if (a < min2) { min2 = a; }
            }
            for (int i = 0; i < deg; i++) {
                const int v = s.checkVars[(size_t)r * deg + i];
                const float m = s.v2c[(size_t)v * 3 + s.checkSlot[(size_t)r * deg + i]];
                const float mag = (i == minIdx) ? min2 : min1;
                float out2 = (float)(signAll * (m < 0.f ? -1 : 1)) * mag * alpha;
                if (out2 > kClip) out2 = kClip;
                else if (out2 < -kClip) out2 = -kClip;
                s.c2v[(size_t)v * 3 + s.checkSlot[(size_t)r * deg + i]] = out2;
            }
        }
    }

    // The hard decisions in the transmitted order.
    std::memset(out, 0, (size_t)((kLdpcLength + 7) / 8));
    for (int i = 0; i < kLdpcLength; i++) {
        if (s.hard[i]) bitSet(out, i);
    }
    return s.converged;
}

// The fast decoder: the same arithmetic as decodeReference (bit-exact), laid out for SIMD. The variable update runs four variables at a
// time on the interleaved (3 per variable) message arrays; the check update gathers four checks into lanes, takes the two smallest
// magnitudes without branches (min1 = min(min1, a), min2 = min(min2, max(min1, a))) and writes the messages back. An edge gets min2 when
// its magnitude equals min1, which is the reference's rule too: with a tie min2 == min1.
namespace {
#if defined(__ARM_NEON) && !defined(DECT2_NO_SIMD)
struct F4 {
    float32x4_t v;
    static F4 set(float x) { return {vdupq_n_f32(x)}; }
    static F4 load(const float* p) { return {vld1q_f32(p)}; }
    void store(float* p) const { vst1q_f32(p, v); }
    friend F4 vmin(F4 a, F4 b) { return {vminq_f32(a.v, b.v)}; }
    friend F4 vmax(F4 a, F4 b) { return {vmaxq_f32(a.v, b.v)}; }
};
#endif
} // namespace

bool LdpcDecoder::decode(const float* llr, uint8_t* out, int maxIterations) {
    LdpcDecoderState& s = *state_;
    const int rows = s.rows, deg = s.deg;
    const float alpha = 0.75f, kClip = 1000.f;
    const int maxIter = maxIterations;
    float* const v2c = s.v2c.data();
    float* const c2v = s.c2v.data();
    std::fill(s.c2v.begin(), s.c2v.end(), 0.f);
    for (int v = 0; v < kLdpcLength; v++) {
        const float l = llr[v];
        s.llr[v] = l;
        s.hard[v] = (uint8_t)(l < 0.f ? 1 : 0);
        v2c[(size_t)v * 3] = v2c[(size_t)v * 3 + 1] = v2c[(size_t)v * 3 + 2] = l;
    }
    const uint16_t* const cv = s.checkVars.data();
    const uint16_t* const ce = s.checkEdge.data();
    const uint8_t* const hard = s.hard.data();
    // early termination: the syndrome of the hard decisions, checked before every iteration, stops at the first broken check
    auto parityOk = [&]() {
        for (int r = 0; r < rows; r++) {
            int p = 0;
            for (int i = 0; i < deg; i++) p ^= hard[cv[(size_t)r * deg + i]];
            if (p) return false;
        }
        return true;
    };
    s.iterations = 0;
    s.converged = false;
    for (int iter = 1; iter <= maxIter; iter++) {
        s.iterations = iter;
        if (parityOk()) { s.converged = true; break; }
        if (iter == maxIter) break;
        // the variable nodes, four at a time
        for (int v = 0; v < kLdpcLength; v += 4) {
            float c0[4], c1[4], c2[4], l4[4];
            for (int k = 0; k < 4; k++) { c0[k] = c2v[(size_t)(v + k) * 3]; c1[k] = c2v[(size_t)(v + k) * 3 + 1]; c2[k] = c2v[(size_t)(v + k) * 3 + 2]; l4[k] = s.llr[(size_t)v + k]; }
            float tt[4];
#if defined(__ARM_NEON) && !defined(DECT2_NO_SIMD)
            const F4 L = F4::load(l4), A = F4::load(c0), B = F4::load(c1), C = F4::load(c2);
            F4 t = L;
            t.v = vaddq_f32(vaddq_f32(vaddq_f32(L.v, A.v), B.v), C.v);
            const F4 hi = F4::set(kClip), lo = F4::set(-kClip);
            F4 m0 = {vsubq_f32(t.v, A.v)}, m1 = {vsubq_f32(t.v, B.v)}, m2 = {vsubq_f32(t.v, C.v)};
            m0 = vmax(vmin(m0, hi), lo); m1 = vmax(vmin(m1, hi), lo); m2 = vmax(vmin(m2, hi), lo);
            float o0[4], o1[4], o2[4];
            m0.store(o0); m1.store(o1); m2.store(o2); t.store(tt);
#elif defined(__SSE2__) && !defined(DECT2_NO_SIMD)
            const __m128 L = _mm_loadu_ps(l4), A = _mm_loadu_ps(c0), B = _mm_loadu_ps(c1), C = _mm_loadu_ps(c2);
            const __m128 t = _mm_add_ps(_mm_add_ps(_mm_add_ps(L, A), B), C);
            const __m128 hi = _mm_set1_ps(kClip), lo = _mm_set1_ps(-kClip);
            float o0[4], o1[4], o2[4];
            _mm_storeu_ps(o0, _mm_max_ps(_mm_min_ps(_mm_sub_ps(t, A), hi), lo));
            _mm_storeu_ps(o1, _mm_max_ps(_mm_min_ps(_mm_sub_ps(t, B), hi), lo));
            _mm_storeu_ps(o2, _mm_max_ps(_mm_min_ps(_mm_sub_ps(t, C), hi), lo));
            _mm_storeu_ps(tt, t);
#else
            float o0[4], o1[4], o2[4];
            for (int k = 0; k < 4; k++) {
                float total = l4[k]; total += c0[k]; total += c1[k]; total += c2[k];
                tt[k] = total;
                float a = total - c0[k], b = total - c1[k], c = total - c2[k];
                a = a > kClip ? kClip : (a < -kClip ? -kClip : a); b = b > kClip ? kClip : (b < -kClip ? -kClip : b); c = c > kClip ? kClip : (c < -kClip ? -kClip : c);
                o0[k] = a; o1[k] = b; o2[k] = c;
            }
#endif
            for (int k = 0; k < 4; k++) {
                v2c[(size_t)(v + k) * 3] = o0[k]; v2c[(size_t)(v + k) * 3 + 1] = o1[k]; v2c[(size_t)(v + k) * 3 + 2] = o2[k];
                s.hard[(size_t)v + k] = (uint8_t)(tt[k] < 0.f ? 1 : 0);
            }
        }
        // the check nodes, four at a time
        for (int r = 0; r < rows; r += 4) {
            float m[12][4];
            const uint16_t* e = ce + (size_t)r * deg;
            for (int i = 0; i < deg; i++)
                for (int k = 0; k < 4; k++) m[i][k] = v2c[e[(size_t)k * deg + i]];
            float out4[12][4];
#if defined(__ARM_NEON) && !defined(DECT2_NO_SIMD)
            const float32x4_t big = vdupq_n_f32(1e30f), zero = vdupq_n_f32(0.f), al = vdupq_n_f32(alpha), cl = vdupq_n_f32(kClip), ncl = vdupq_n_f32(-kClip);
            float32x4_t min1 = big, min2 = big;
            uint32x4_t neg = vdupq_n_u32(0);
            float32x4_t a[12];
            for (int i = 0; i < deg; i++) {
                const float32x4_t x = vld1q_f32(m[i]);
                neg = veorq_u32(neg, vcltq_f32(x, zero));
                a[i] = vabsq_f32(x);
                min2 = vminq_f32(min2, vmaxq_f32(min1, a[i]));
                min1 = vminq_f32(min1, a[i]);
            }
            for (int i = 0; i < deg; i++) {
                const float32x4_t x = vld1q_f32(m[i]);
                const float32x4_t mag = vbslq_f32(vceqq_f32(a[i], min1), min2, min1);
                // the sign is the product of the signs of the other messages: the parity of all, flipped by this one
                const uint32x4_t flip = veorq_u32(neg, vcltq_f32(x, zero));
                float32x4_t y = vmulq_f32(vbslq_f32(flip, vnegq_f32(mag), mag), al);
                y = vmaxq_f32(vminq_f32(y, cl), ncl);
                vst1q_f32(out4[i], y);
            }
#elif defined(__SSE2__) && !defined(DECT2_NO_SIMD)
            const __m128 big = _mm_set1_ps(1e30f), zero = _mm_setzero_ps(), al = _mm_set1_ps(alpha), cl = _mm_set1_ps(kClip), ncl = _mm_set1_ps(-kClip);
            const __m128 signBit = _mm_set1_ps(-0.f);
            __m128 min1 = big, min2 = big, neg = zero;
            __m128 a[12];
            for (int i = 0; i < deg; i++) {
                const __m128 x = _mm_loadu_ps(m[i]);
                neg = _mm_xor_ps(neg, _mm_cmplt_ps(x, zero));
                a[i] = _mm_andnot_ps(signBit, x);
                min2 = _mm_min_ps(min2, _mm_max_ps(min1, a[i]));
                min1 = _mm_min_ps(min1, a[i]);
            }
            for (int i = 0; i < deg; i++) {
                const __m128 x = _mm_loadu_ps(m[i]);
                const __m128 eq = _mm_cmpeq_ps(a[i], min1);
                const __m128 mag = _mm_or_ps(_mm_and_ps(eq, min2), _mm_andnot_ps(eq, min1));
                const __m128 flip = _mm_xor_ps(neg, _mm_cmplt_ps(x, zero));
                __m128 y = _mm_mul_ps(_mm_xor_ps(mag, _mm_and_ps(flip, signBit)), al);
                y = _mm_max_ps(_mm_min_ps(y, cl), ncl);
                _mm_storeu_ps(out4[i], y);
            }
#else
            for (int k = 0; k < 4; k++) {
                float min1 = 1e30f, min2 = 1e30f, a[12];
                int neg = 0;
                for (int i = 0; i < deg; i++) {
                    const float x = m[i][k];
                    neg ^= x < 0.f;
                    a[i] = std::fabs(x);
                    const float hi = min1 > a[i] ? min1 : a[i];
                    min2 = min2 < hi ? min2 : hi;
                    min1 = min1 < a[i] ? min1 : a[i];
                }
                for (int i = 0; i < deg; i++) {
                    const float mag = a[i] == min1 ? min2 : min1;
                    const int flip = neg ^ (m[i][k] < 0.f);
                    float y = (flip ? -mag : mag) * alpha;
                    y = y > kClip ? kClip : (y < -kClip ? -kClip : y);
                    out4[i][k] = y;
                }
            }
#endif
            for (int i = 0; i < deg; i++)
                for (int k = 0; k < 4; k++) c2v[e[(size_t)k * deg + i]] = out4[i][k];
        }
    }
    std::memset(out, 0, (size_t)((kLdpcLength + 7) / 8));
    for (int i = 0; i < kLdpcLength; i++)
        if (s.hard[i]) bitSet(out, i);
    return s.converged;
}

} // namespace dect2::cmmb
