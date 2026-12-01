// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

/* Layered normalised min-sum LDPC decoding on sixteen int16 lanes: sixteen code words ride the sixteen lanes of one AVX2 vector, so every
 * load, subtract, compare and select of a check serves sixteen blocks. Lanes never interact; an unused lane holds the all-zero word.
 *
 * Where it comes from: the kernel of the author's own ATSC 3.0 receiver (github.com/Felbs/atsc3, lab/ldpc_layered_kernel.c, experiments
 * E131 and E136 there), contributed here by its author. The idea of several blocks per vector with the layered schedule was learned from
 * this repository's 8-bit decoder (atsc3_ldpc.cpp); int16 keeps the quantiser step at 1/1024 of the mean LLR, which the 8-bit lanes could
 * not (they lost blocks near the threshold), at half the memory traffic of float32.
 *
 *   - the caller scales the batch so that its mean |LLR| is 1024 units (scale = 1024 / mean); posteriors clamp at +-Q16_POST, messages at
 *     +-Q16_MSG, all adds and subtracts saturate, so tot - msg cannot overflow;
 *   - the syndrome is checked before the first sweep (a clean block retires with its = 0) and after each one;
 *   - check-node messages are kept packed: per check the two scaled magnitudes and the index of the first minimum (3 x 16 int16), per edge
 *     one sign bit a lane. A message is sign x (edge is the first minimum ? m_first : m_others), rebuilt exactly;
 *   - corr != 0: the two-minimum correction of the check rule (box-plus of the two minima for the edges that are not the smallest);
 *   - abort (abort_k > 0): a lane that still has more than abort_t unsatisfied checks after abort_k sweeps is given up (its conv stays 0);
 *     abort_stall > 0 also gives up a lane whose count has not improved for that many sweeps.
 *
 * x86-64 with AVX2 and FMA only (checked at run time); elsewhere, and with another compiler than GCC or Clang, the function returns -3
 * and the caller keeps its own decoder. Compiled with -ffp-contract=off: the correction's float arithmetic is not to be fused.
 *
 * work: n * 16 + nc * 48 + nedges int16. Returns 0; -1 a check with more than MAX_ROW_DEG edges; -2 nblk out of 1..16; -3 no AVX2. */
#include "dect2/atsc3/atsc3_ldpc_q16.h"
#include <stddef.h>
#include <string.h>

#define MAX_ROW_DEG 128
#define Q16_LANES 16
#define Q16_POST 24576
#define Q16_MSG 8191
#define Q16_SYN_CHUNK 64

#if (defined(__x86_64__) || defined(_M_X64)) && (defined(__GNUC__) || defined(__clang__))
#define DECT2_LDPC_Q16_X86 1
#include <immintrin.h>

__attribute__((target("avx2")))
static inline __m256i q16_scale(__m256i mag, __m256i alpha_q15)
{
    /* unsigned 16-bit magnitudes (<= Q16_POST + Q16_MSG < 32768) x alpha (Q15): mulhrs = (a*b + 2^14) >> 15 */
    return _mm256_mulhrs_epi16(mag, alpha_q15);
}

/* ln(1 + e^-t), t >= 0, as the largest of four tangents (the f32 kernel's); on 8 floats */
__attribute__((target("avx2,fma")))
static inline __m256 softplus_neg8(__m256 t)
{
    __m256 r = _mm256_fnmadd_ps(_mm256_set1_ps(0.4378235f), t, _mm256_set1_ps(0.8259394f));   /* tangent at 0.25 */
    r = _mm256_max_ps(r, _mm256_fnmadd_ps(_mm256_set1_ps(0.2689414f), t, _mm256_set1_ps(0.5822404f)));   /* 1.0 */
    r = _mm256_max_ps(r, _mm256_fnmadd_ps(_mm256_set1_ps(0.1192029f), t, _mm256_set1_ps(0.3652897f)));   /* 2.0 */
    r = _mm256_max_ps(r, _mm256_fnmadd_ps(_mm256_set1_ps(0.0293122f), t, _mm256_set1_ps(0.1323831f)));   /* 3.5 */
    return _mm256_max_ps(r, _mm256_setzero_ps());
}

/* the corrected magnitude for every edge but the first-minimum one:
 *   max(0, min1 + f(min1 + min2) - f(min2 - min1)),  f = ln(1 + e^-t),
 * in LLR units: the lanes hold mins in Q16 units, `inv` = 1 / units-per-LLR */
__attribute__((target("avx2,fma")))
static inline __m256i q16_boxplus(__m256i min1, __m256i min2, float inv, float units)
{
    const __m256 invv = _mm256_set1_ps(inv), unitsv = _mm256_set1_ps(units);
    __m256i out_lo, out_hi;
    {
        const __m256 a = _mm256_mul_ps(_mm256_cvtepi32_ps(_mm256_cvtepu16_epi32(_mm256_castsi256_si128(min1))), invv);
        const __m256 b = _mm256_mul_ps(_mm256_cvtepi32_ps(_mm256_cvtepu16_epi32(_mm256_castsi256_si128(min2))), invv);
        __m256 c = _mm256_sub_ps(_mm256_add_ps(a, softplus_neg8(_mm256_add_ps(a, b))), softplus_neg8(_mm256_sub_ps(b, a)));
        c = _mm256_max_ps(c, _mm256_setzero_ps());
        out_lo = _mm256_cvtps_epi32(_mm256_mul_ps(c, unitsv));
    }
    {
        const __m256 a = _mm256_mul_ps(_mm256_cvtepi32_ps(_mm256_cvtepu16_epi32(_mm256_extracti128_si256(min1, 1))), invv);
        const __m256 b = _mm256_mul_ps(_mm256_cvtepi32_ps(_mm256_cvtepu16_epi32(_mm256_extracti128_si256(min2, 1))), invv);
        __m256 c = _mm256_sub_ps(_mm256_add_ps(a, softplus_neg8(_mm256_add_ps(a, b))), softplus_neg8(_mm256_sub_ps(b, a)));
        c = _mm256_max_ps(c, _mm256_setzero_ps());
        out_hi = _mm256_cvtps_epi32(_mm256_mul_ps(c, unitsv));
    }
    /* int32 -> uint16 saturating, lanes back in order (packus works per 128-bit half) */
    const __m256i packed = _mm256_packus_epi32(out_lo, out_hi);
    return _mm256_permute4x64_epi64(packed, 0xD8);
}

/* sixteen LLRs of one lane -> sixteen clamped int16 (round half away from zero, as the scalar loop) */
__attribute__((target("avx2,fma")))
static inline __m256i q16_quant16(const float *p, __m256 scalev)
{
    const __m256 half = _mm256_set1_ps(0.5f), nhalf = _mm256_set1_ps(-0.5f), zf = _mm256_setzero_ps();
    const __m256 x0 = _mm256_mul_ps(_mm256_loadu_ps(p), scalev);
    const __m256 x1 = _mm256_mul_ps(_mm256_loadu_ps(p + 8), scalev);
    const __m256i q0 = _mm256_cvttps_epi32(_mm256_add_ps(x0, _mm256_blendv_ps(nhalf, half, _mm256_cmp_ps(x0, zf, _CMP_GE_OQ))));
    const __m256i q1 = _mm256_cvttps_epi32(_mm256_add_ps(x1, _mm256_blendv_ps(nhalf, half, _mm256_cmp_ps(x1, zf, _CMP_GE_OQ))));
    /* int32 -> int16 saturating (per 128-bit half, so put the halves back in order), then the posterior clamp */
    const __m256i q = _mm256_permute4x64_epi64(_mm256_packs_epi32(q0, q1), 0xD8);
    return _mm256_min_epi16(_mm256_max_epi16(q, _mm256_set1_epi16(-Q16_POST)), _mm256_set1_epi16(Q16_POST));
}

/* r[b] = sixteen values of lane b  ->  r[i] = the sixteen lanes of value i */
__attribute__((target("avx2")))
static inline void q16_transpose16(__m256i *r)
{
    __m256i a[16], b[16], c[16];
    int g, k;
    for (k = 0; k < 16; k += 2) {
        a[k] = _mm256_unpacklo_epi16(r[k], r[k + 1]);
        a[k + 1] = _mm256_unpackhi_epi16(r[k], r[k + 1]);
    }
    for (g = 0; g < 16; g += 8) {
        b[g + 0] = _mm256_unpacklo_epi32(a[g + 0], a[g + 2]);
        b[g + 1] = _mm256_unpackhi_epi32(a[g + 0], a[g + 2]);
        b[g + 2] = _mm256_unpacklo_epi32(a[g + 1], a[g + 3]);
        b[g + 3] = _mm256_unpackhi_epi32(a[g + 1], a[g + 3]);
        b[g + 4] = _mm256_unpacklo_epi32(a[g + 4], a[g + 6]);
        b[g + 5] = _mm256_unpackhi_epi32(a[g + 4], a[g + 6]);
        b[g + 6] = _mm256_unpacklo_epi32(a[g + 5], a[g + 7]);
        b[g + 7] = _mm256_unpackhi_epi32(a[g + 5], a[g + 7]);
        c[g + 0] = _mm256_unpacklo_epi64(b[g + 0], b[g + 4]);
        c[g + 1] = _mm256_unpackhi_epi64(b[g + 0], b[g + 4]);
        c[g + 2] = _mm256_unpacklo_epi64(b[g + 1], b[g + 5]);
        c[g + 3] = _mm256_unpackhi_epi64(b[g + 1], b[g + 5]);
        c[g + 4] = _mm256_unpacklo_epi64(b[g + 2], b[g + 6]);
        c[g + 5] = _mm256_unpackhi_epi64(b[g + 2], b[g + 6]);
        c[g + 6] = _mm256_unpacklo_epi64(b[g + 3], b[g + 7]);
        c[g + 7] = _mm256_unpackhi_epi64(b[g + 3], b[g + 7]);
    }
    /* c[j] holds lanes 0-7 of values j and 8 + j, c[8 + j] lanes 8-15 of the same two */
    for (k = 0; k < 8; k++) {
        r[k] = _mm256_permute2x128_si256(c[k], c[8 + k], 0x20);
        r[8 + k] = _mm256_permute2x128_si256(c[k], c[8 + k], 0x31);
    }
}

__attribute__((target("avx2,fma")))
static void q16_load(const float *llr, int32_t nblk, int32_t n, float scale, int16_t *tot)
{
    const __m256 scalev = _mm256_set1_ps(scale);
    __m256i r[Q16_LANES];
    int32_t i = 0, b;
    for (; i + 16 <= n; i += 16) {
        for (b = 0; b < nblk; b++) r[b] = q16_quant16(llr + (size_t)b * n + i, scalev);
        for (; b < Q16_LANES; b++) r[b] = _mm256_setzero_si256();
        q16_transpose16(r);
        for (b = 0; b < 16; b++)
            _mm256_storeu_si256((__m256i *)(tot + ((size_t)i + b) * Q16_LANES), r[b]);
    }
    for (; i < n; i++) {
        int16_t *row = tot + (size_t)i * Q16_LANES;
        for (b = 0; b < Q16_LANES; b++) {
            if (b >= nblk) { row[b] = 0; continue; }
            float x = llr[(size_t)b * n + i] * scale;
            int32_t q = (int32_t)(x >= 0.0f ? x + 0.5f : x - 0.5f);
            if (q > Q16_POST) q = Q16_POST;
            if (q < -Q16_POST) q = -Q16_POST;
            row[b] = (int16_t)q;
        }
    }
}

/* unsatisfied checks per lane (saturating int16).  exact = 0: the pass may stop once every lane
 * of the live mask has one -- the counts are then only good for "zero or not". */
__attribute__((target("avx2")))
static inline void q16_syndrome(const int16_t *tot, int32_t nc, const int32_t *cptr, const int32_t *cidx,
                                int32_t exact, __m256i live, int16_t *bc16)
{
    const __m256i zero = _mm256_setzero_si256();
    __m256i badcnt = zero;
    int32_t c = 0, e;
    while (c < nc) {
        int32_t stop = c + Q16_SYN_CHUNK;
        if (stop > nc) stop = nc;
        for (; c < stop; c++) {
            __m256i par = zero;
            for (e = cptr[c]; e < cptr[c + 1]; e++)
                par = _mm256_xor_si256(par, _mm256_cmpgt_epi16(zero,
                    _mm256_loadu_si256((const __m256i *)(tot + (size_t)cidx[e] * Q16_LANES))));
            badcnt = _mm256_subs_epi16(badcnt, par);
        }
        if (!exact && _mm256_testz_si256(_mm256_cmpeq_epi16(badcnt, zero), live)) break;
    }
    _mm256_storeu_si256((__m256i *)bc16, badcnt);
}

/* one sweep over the checks.  packed = 0: messages in msg (nedges x 16).  packed = 1: in chk
 * (nc x 48: m_others, m_first, first) and sg (one sign mask an edge).  fresh = 1: the messages
 * are zero and are not read. */
__attribute__((target("avx2,fma"), always_inline))
static inline void q16_sweep(int16_t *tot, int16_t *msg, int16_t *chk, uint16_t *sg,
                             int32_t nc, const int32_t *cptr, const int32_t *cidx,
                             int32_t corr, float inv, float units, __m256i alpha_q15,
                             const int packed, const int fresh)
{
    const __m256i zero = _mm256_setzero_si256();
    const __m256i one16 = _mm256_set1_epi16(1);
    const __m256i big = _mm256_set1_epi16((short)0x7FFF);
    const __m256i msgmax = _mm256_set1_epi16(Q16_MSG);
    const __m256i pmax = _mm256_set1_epi16(Q16_POST), pmin = _mm256_set1_epi16(-Q16_POST);
    const __m256i bitsel = _mm256_setr_epi16(1, 2, 4, 8, 16, 32, 64, 128, 256, 512, 1024, 2048,
                                             4096, 8192, 16384, (short)0x8000);
    __m256i v[MAX_ROW_DEG];
    int32_t c, e;
    for (c = 0; c < nc; c++) {
        const int32_t e0 = cptr[c], e1 = cptr[c + 1];
        __m256i min1 = big, min2 = big, first = _mm256_set1_epi16(-1), par = zero;
        __m256i mo = zero, mf = zero, fi = zero;
        if (packed && !fresh) {
            mo = _mm256_loadu_si256((const __m256i *)(chk + (size_t)c * 48));
            mf = _mm256_loadu_si256((const __m256i *)(chk + (size_t)c * 48 + 16));
            fi = _mm256_loadu_si256((const __m256i *)(chk + (size_t)c * 48 + 32));
        }
        for (e = e0; e < e1; e++) {
            const __m256i jv = _mm256_set1_epi16((short)(e - e0));
            const __m256i t = _mm256_loadu_si256((const __m256i *)(tot + (size_t)cidx[e] * Q16_LANES));
            __m256i vv;
            if (fresh) {
                vv = t;
            } else if (packed) {
                const __m256i omag = _mm256_blendv_epi8(mo, mf, _mm256_cmpeq_epi16(fi, jv));
                const __m256i s = _mm256_and_si256(_mm256_set1_epi16((short)sg[e]), bitsel);
                const __m256i oneg = _mm256_cmpeq_epi16(s, bitsel);
                vv = _mm256_subs_epi16(t, _mm256_sign_epi16(omag, _mm256_or_si256(oneg, one16)));
            } else {
                vv = _mm256_subs_epi16(t, _mm256_loadu_si256((const __m256i *)(msg + (size_t)e * Q16_LANES)));
            }
            v[e - e0] = vv;
            par = _mm256_xor_si256(par, _mm256_cmpgt_epi16(zero, vv));
            const __m256i mag = _mm256_abs_epi16(vv);
            const __m256i lt1 = _mm256_cmpgt_epi16(min1, mag);
            const __m256i lt2 = _mm256_cmpgt_epi16(min2, mag);
            min2 = _mm256_blendv_epi8(_mm256_blendv_epi8(min2, mag, lt2), min1, lt1);
            min1 = _mm256_blendv_epi8(min1, mag, lt1);
            first = _mm256_blendv_epi8(first, jv, lt1);
        }
        __m256i others = min1;
        if (corr) others = q16_boxplus(min1, min2, inv, units);
        const __m256i m_others = _mm256_min_epu16(q16_scale(others, alpha_q15), msgmax);
        const __m256i m_first = _mm256_min_epu16(q16_scale(min2, alpha_q15), msgmax);
        if (packed) {
            _mm256_storeu_si256((__m256i *)(chk + (size_t)c * 48), m_others);
            _mm256_storeu_si256((__m256i *)(chk + (size_t)c * 48 + 16), m_first);
            _mm256_storeu_si256((__m256i *)(chk + (size_t)c * 48 + 32), first);
        }
        for (e = e0; e < e1; e++) {
            const __m256i vv = v[e - e0];
            const __m256i isfirst = _mm256_cmpeq_epi16(first, _mm256_set1_epi16((short)(e - e0)));
            const __m256i mag = _mm256_blendv_epi8(m_others, m_first, isfirst);
            const __m256i neg = _mm256_xor_si256(par, _mm256_cmpgt_epi16(zero, vv));
            const __m256i val = _mm256_sign_epi16(mag, _mm256_or_si256(neg, one16));
            if (packed) {
                /* lane b negative -> bit b: bytes 0-7 of each half, then the two halves side by side */
                const uint32_t mm = (uint32_t)_mm256_movemask_epi8(_mm256_packs_epi16(neg, zero));
                sg[e] = (uint16_t)(mm | (mm >> 8));
            } else {
                _mm256_storeu_si256((__m256i *)(msg + (size_t)e * Q16_LANES), val);
            }
            const __m256i nt = _mm256_min_epi16(_mm256_max_epi16(_mm256_adds_epi16(vv, val), pmin), pmax);
            _mm256_storeu_si256((__m256i *)(tot + (size_t)cidx[e] * Q16_LANES), nt);
        }
    }
}

__attribute__((target("avx2,fma"), always_inline))
static inline int32_t layered_q16_core(const float *llr, int32_t nblk, int32_t n,
                                       int32_t nc, int32_t nedges,
                                       const int32_t *cptr, const int32_t *cidx,
                                       int32_t iters, float alpha, float scale, int32_t corr,
                                       int32_t abort_k, int32_t abort_t, int32_t abort_stall,
                                       uint8_t *bits, uint8_t *conv, int32_t *its,
                                       int32_t *bad, int16_t *work, const int packed)
{
    int16_t *tot = work;                                   /* n x 16 */
    int16_t *msg = work + (size_t)n * Q16_LANES;           /* dense: nedges x 16 */
    int16_t *chk = msg;                                    /* packed: nc x 48 */
    uint16_t *sg = (uint16_t *)(chk + (size_t)nc * 48);    /* packed: nedges */
    int32_t aq = (int32_t)(alpha * 32768.0f + 0.5f);
    if (aq < 1) aq = 1;
    if (aq > 32767) aq = 32767;
    const __m256i alpha_q15 = _mm256_set1_epi16((short)aq);
    const float inv = 1.0f / scale, units = scale;
    int32_t c, i, b;
    (void)nedges;
    for (c = 0; c < nc; c++)
        if (cptr[c + 1] - cptr[c] > MAX_ROW_DEG) return -1;
    if (nblk <= 0 || nblk > Q16_LANES) return -2;
    q16_load(llr, nblk, n, scale, tot);
    uint8_t done[Q16_LANES];
    for (b = 0; b < Q16_LANES; b++) done[b] = b >= nblk;
    int32_t last_bc[Q16_LANES], stall[Q16_LANES];
    for (b = 0; b < Q16_LANES; b++) { last_bc[b] = 0x7fffffff; stall[b] = 0; }
    for (b = 0; b < nblk; b++) { conv[b] = 0; its[b] = iters; bad[b] = -1; }
    int32_t ndone = Q16_LANES - nblk;
    for (int32_t it = 0; it <= iters; it++) {
        /* the counts themselves are read by the abort rule, by the stall rule and by the bad output */
        const int32_t exact = it == iters || abort_stall > 0 || (abort_k > 0 && it >= abort_k && abort_t > 0);
        int16_t bc16[Q16_LANES], lv[Q16_LANES];
        for (b = 0; b < Q16_LANES; b++) lv[b] = done[b] ? 0 : -1;
        q16_syndrome(tot, nc, cptr, cidx, exact, _mm256_loadu_si256((const __m256i *)lv), bc16);
        for (b = 0; b < nblk; b++) {
            if (done[b]) continue;
            const int32_t bcb = bc16[b];
            int32_t give_up = 0;
            if (abort_k > 0 && it >= abort_k && bcb != 0) {
                if (abort_t > 0 && bcb >= abort_t) give_up = 1;
                if (abort_stall > 0 && stall[b] >= abort_stall) give_up = 1;
            }
            if (bcb >= last_bc[b]) stall[b]++; else stall[b] = 0;
            last_bc[b] = bcb;
            if (bcb == 0 || it == iters || give_up) {
                uint8_t *bout = bits + (size_t)b * n;
                for (i = 0; i < n; i++) bout[i] = tot[(size_t)i * Q16_LANES + b] < 0;
                if (bcb == 0) { conv[b] = 1; its[b] = it; bad[b] = 0; }
                else          { its[b] = it; bad[b] = bcb; }
                done[b] = 1;
                ndone++;
            }
        }
        if (ndone == Q16_LANES || it == iters) break;
        if (it == 0)
            q16_sweep(tot, msg, chk, sg, nc, cptr, cidx, corr, inv, units, alpha_q15, packed, 1);
        else
            q16_sweep(tot, msg, chk, sg, nc, cptr, cidx, corr, inv, units, alpha_q15, packed, 0);
    }
    return 0;
}

__attribute__((target("avx2,fma")))
static int32_t layered_q16c_avx2(const float *llr, int32_t nblk, int32_t n,
                                 int32_t nc, int32_t nedges,
                                 const int32_t *cptr, const int32_t *cidx,
                                 int32_t iters, float alpha, float scale, int32_t corr,
                                 int32_t abort_k, int32_t abort_t, int32_t abort_stall,
                                 uint8_t *bits, uint8_t *conv, int32_t *its,
                                 int32_t *bad, int16_t *work)
{
    return layered_q16_core(llr, nblk, n, nc, nedges, cptr, cidx, iters, alpha, scale, corr,
                            abort_k, abort_t, abort_stall, bits, conv, its, bad, work, 1);
}
#endif

int32_t dect2_ldpc_q16_available(void)
{
#ifdef DECT2_LDPC_Q16_X86
    return __builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma") ? 1 : 0;
#else
    return 0;
#endif
}

int32_t dect2_ldpc_layered_q16(const float *llr, int32_t nblk, int32_t n, int32_t nc, int32_t nedges,
                               const int32_t *cptr, const int32_t *cidx,
                               int32_t iters, float alpha, float scale, int32_t corr,
                               int32_t abort_k, int32_t abort_t, int32_t abort_stall,
                               uint8_t *bits, uint8_t *conv, int32_t *its, int32_t *bad, int16_t *work)
{
#ifdef DECT2_LDPC_Q16_X86
    if (__builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma"))
        return layered_q16c_avx2(llr, nblk, n, nc, nedges, cptr, cidx, iters, alpha, scale, corr,
                                 abort_k, abort_t, abort_stall, bits, conv, its, bad, work);
#endif
    (void)llr; (void)nblk; (void)n; (void)nc; (void)nedges; (void)cptr; (void)cidx;
    (void)iters; (void)alpha; (void)scale; (void)corr; (void)abort_k; (void)abort_t; (void)abort_stall;
    (void)bits; (void)conv; (void)its; (void)bad; (void)work;
    return -3;
}
