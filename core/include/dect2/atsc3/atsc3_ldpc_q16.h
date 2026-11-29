// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Layered min-sum LDPC decoding of up to sixteen code words at once on int16 lanes (atsc3_ldpc_q16.c; AVX2 only, else it returns -3).
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// 1 when this machine runs the kernel (x86-64 with AVX2 and FMA, built with GCC or Clang).
int32_t dect2_ldpc_q16_available(void);

// llr: nblk rows of n float LLRs (positive = bit 0), row after row. cptr / cidx: the checks in CSR form (check c has the variables
// cidx[cptr[c] .. cptr[c + 1])), nc checks, nedges = cptr[nc]. scale: LLR units per 1.0 (1024 / mean |LLR| of the batch).
// bits: nblk rows of n hard decisions (0 / 1). conv[b]: 1 when word b satisfies every check. its[b]: sweeps taken. bad[b]: unsatisfied
// checks left. work: n * 16 + nc * 48 + nedges int16. Returns 0, or negative when nothing was decoded (see the .c file).
int32_t dect2_ldpc_layered_q16(const float* llr, int32_t nblk, int32_t n, int32_t nc, int32_t nedges, const int32_t* cptr, const int32_t* cidx,
                               int32_t iters, float alpha, float scale, int32_t corr, int32_t abort_k, int32_t abort_t, int32_t abort_stall,
                               uint8_t* bits, uint8_t* conv, int32_t* its, int32_t* bad, int16_t* work);

#ifdef __cplusplus
}
#endif
