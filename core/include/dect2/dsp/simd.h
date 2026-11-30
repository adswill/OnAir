// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

#pragma once
// Runtime-dispatched vector code for x86-64 (Linux, Windows, Intel Macs). The release programs are built for the x86-64 baseline (SSE2) so
// that they start on any 64-bit PC (issue #74); the hot loops are compiled a second time for AVX2 + FMA and picked at run time when the
// processor has them. ifunc / target_clones exist only on Linux, so the dispatch is done by hand:
//
//   DECT2_SIMD_BODY void fooBody(const float* a, int n) { ... }            // the code, written once
//   DECT2_AVX2_DISPATCH(void, foo, (const float* a, int n), (a, n))       // defines foo(): AVX2 copy or baseline copy
//
// The body is always inlined, into an AVX2 wrapper (compiled with target("avx2,fma")) and into the baseline path. Other targets compile the
// plain function. ARM uses NEON intrinsics where they exist (guarded by __ARM_NEON) and the compiler's own vectoriser elsewhere.
#if defined(__GNUC__) && defined(__x86_64__) && !defined(DECT2_NO_SIMD)
#include <cstdlib>
#include <cstring>
#define DECT2_X86_DISPATCH 1
#define DECT2_AVX2_TARGET __attribute__((target("avx2,fma")))
#define DECT2_SIMD_BODY static inline __attribute__((always_inline))
#define DECT2_SIMD_MEMBER_BODY inline __attribute__((always_inline))
namespace dect2 {
// true on a processor (and operating system) that runs AVX2 and FMA; computed once
inline bool cpuHasAvx2() {
#if defined(DECT2_TEST_FORCE_AVX2)   // tests under an emulator that runs AVX2 but does not report it (Rosetta 2)
    static const bool v = true;
#else
    // ONAIR_SIMD=sse4 (or sse2) in the environment hides AVX2, to measure what a processor without it (Celeron N5105, issue #734) does
    static const bool v = [] {
        const char* o = getenv("ONAIR_SIMD");
        if (o && (!strcmp(o, "sse4") || !strcmp(o, "sse2") || !strcmp(o, "off"))) return false;
        __builtin_cpu_init(); return __builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma");
    }();
#endif
    return v;
}
} // namespace dect2
#define DECT2_AVX2_DISPATCH(ret, name, params, args) \
    DECT2_AVX2_TARGET static ret name##Avx2 params { return name##Body args; } \
    ret name params { if (::dect2::cpuHasAvx2()) return name##Avx2 args; return name##Body args; }
#else
#define DECT2_AVX2_TARGET
#define DECT2_SIMD_BODY static inline
#define DECT2_SIMD_MEMBER_BODY inline
#define DECT2_AVX2_DISPATCH(ret, name, params, args) \
    ret name params { return name##Body args; }
#endif

// Exact floor and round-half-away-from-zero to an integer without a libm call. The x86-64 baseline (SSE2) has no rounding instruction, so
// std::floor and std::lround there are function calls (a few per sample in the receivers' inner loops); elsewhere (ARM, SSE4.1 builds) they
// stay the library functions, which compile to one instruction. Same results for finite |x| < 2^52 (the truncation and x - trunc(x) are exact).
#include <cmath>
#include <cstdint>
namespace dect2 {
#if defined(__x86_64__) && !defined(__SSE4_1__)
inline int64_t ifloor(double x) { const int64_t i = (int64_t)x; return i - (int64_t)((double)i > x); }
inline int32_t ifloorf(float x) { const int32_t i = (int32_t)x; return i - (int32_t)((float)i > x); }
inline int64_t iround(double x) { const int64_t i = (int64_t)x; const double f = x - (double)i; return i + (int64_t)(f >= 0.5) - (int64_t)(f <= -0.5); }
#else
inline int64_t ifloor(double x) { return (int64_t)std::floor(x); }
inline int32_t ifloorf(float x) { return (int32_t)std::floor(x); }
inline int64_t iround(double x) { return (int64_t)std::lround(x); }
#endif
} // namespace dect2

// Flush-to-zero and denormals-are-zero for the scope (x86: MXCSR, restored at the end). Denormal operands cost a microcode assist of about a
// hundred cycles each on x86; the receivers' decaying filters and accumulators can reach them on silence. ARM: nothing (results unchanged there).
#if defined(__x86_64__) || defined(_M_X64)
#include <xmmintrin.h>
namespace dect2 {
struct DenormalsOff {
    unsigned old;
    DenormalsOff() : old(_mm_getcsr()) { _mm_setcsr(old | 0x8040u); }
    ~DenormalsOff() { _mm_setcsr(old); }
    DenormalsOff(const DenormalsOff&) = delete;
    DenormalsOff& operator=(const DenormalsOff&) = delete;
};
} // namespace dect2
#else
namespace dect2 { struct DenormalsOff { DenormalsOff() {} DenormalsOff(const DenormalsOff&) = delete; DenormalsOff& operator=(const DenormalsOff&) = delete; }; }
#endif
