// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (c) 2026 the magpie-image-viewer authors
// CPU instruction-set detection (moved from sharplib's sharp.cpp). The enum values are sharplib's SHARP_ISA_*
// constants, so sharp_set_isa() keeps its meaning. Policy such as the SHARP_ISA environment override stays in the
// library, not here.
#pragma once
#include <cstdint>

#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
#define IC_HAVE_X86 1
#if defined(_MSC_VER)
#include <intrin.h>
#else
#include <cpuid.h>
#endif
#elif defined(__aarch64__) || defined(_M_ARM64)
#define IC_HAVE_NEON 1
#endif

namespace ic {

enum class Isa { scalar = 0, avx2 = 1, avx512 = 2, neon = 3 };

namespace detail {
#if defined(IC_HAVE_X86)
inline void cpuid(int leaf, int sub, unsigned r[4])
{
#if defined(_MSC_VER)
    int t[4];
    __cpuidex(t, leaf, sub);
    for (int i = 0; i < 4; i++) r[i] = (unsigned)t[i];
#else
    __cpuid_count(leaf, sub, r[0], r[1], r[2], r[3]);
#endif
}

inline uint64_t xgetbv0()
{
#if defined(_MSC_VER)
    return _xgetbv(0);
#else
    unsigned eax, edx;
    __asm__ volatile("xgetbv" : "=a"(eax), "=d"(edx) : "c"(0));
    return ((uint64_t)edx << 32) | eax;
#endif
}
#endif

inline Isa detect_best()
{
#if defined(IC_HAVE_X86)
    unsigned r[4];
    cpuid(0, 0, r);
    if (r[0] < 7) return Isa::scalar;
    cpuid(1, 0, r);
    bool osxsave = (r[2] >> 27) & 1, avx = (r[2] >> 28) & 1;
    if (!(osxsave && avx)) return Isa::scalar;
    uint64_t xcr0 = xgetbv0();
    if ((xcr0 & 6) != 6) return Isa::scalar; /* XMM + YMM state */
    cpuid(7, 0, r);
    bool avx2 = (r[1] >> 5) & 1;
    bool f = (r[1] >> 16) & 1, dq = (r[1] >> 17) & 1, bw = (r[1] >> 30) & 1, vl = (r[1] >> 31) & 1;
    if (!avx2) return Isa::scalar;
    if (f && dq && bw && vl && (xcr0 & 0xe0) == 0xe0) /* opmask + ZMM state */
        return Isa::avx512;
    return Isa::avx2;
#elif defined(IC_HAVE_NEON)
    return Isa::neon; /* part of the AArch64 baseline */
#else
    return Isa::scalar;
#endif
}
} // namespace detail

// The best path the CPU supports, detected once (a function-local static: its initialisation is thread-safe, so
// concurrent first calls neither race nor detect twice).
inline Isa best_isa()
{
    static const Isa best = detail::detect_best();
    return best;
}

// A path this build and CPU can run: scalar always, the best path and the x86 paths below it.
inline bool isa_available(Isa isa)
{
    if (isa == Isa::scalar) return true;
    const Isa best = best_isa();
    if (isa == best) return true;
    return (int)best <= (int)Isa::avx512 && (int)isa >= (int)Isa::scalar && (int)isa < (int)best;
}

inline const char *isa_name(Isa isa)
{
    switch (isa) {
    case Isa::scalar: return "scalar";
    case Isa::avx2: return "avx2";
    case Isa::avx512: return "avx512";
    case Isa::neon: return "neon";
    }
    return "?";
}

} // namespace ic
