// funacan - architecture-independent SoftFloat ABI probe.
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The C library and its C++ consumers must agree on the size, alignment and
// field offsets of the pass-by-value SoftFloat types.  This header is
// compiled once as C and once as C++; test_softfloat.cpp compares the two
// views at run time.  It deliberately does not assume a particular struct
// size: extFloat80_t is 12 bytes on the i386 ABI and 16 bytes on ABIs that
// align uint64_t to 8 bytes.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "platform.h"

#ifdef __cplusplus
extern "C" {
#endif
#include "softfloat.h"

typedef struct {
    size_t extf80_size;
    size_t extf80_align;
    size_t extf80_signif_offset;
    size_t extf80_signexp_offset;
    size_t f32_size;
    size_t f64_size;
    size_t f128_size;
} SoftFloatAbiInfo;

SoftFloatAbiInfo softfloat_abi_from_c(void);
SoftFloatAbiInfo softfloat_abi_from_cpp(void);
#ifdef __cplusplus
}
#endif

#if defined(__cplusplus)
#define SOFTFLOAT_ABI_ALIGNOF(T) alignof(T)
#elif defined(__GNUC__)
#define SOFTFLOAT_ABI_ALIGNOF(T) __alignof__(T)
#else
#define SOFTFLOAT_ABI_ALIGNOF(T) _Alignof(T)
#endif

static inline SoftFloatAbiInfo softfloat_abi_info(void) {
    SoftFloatAbiInfo info;
    info.extf80_size = sizeof(extFloat80_t);
    info.extf80_align = SOFTFLOAT_ABI_ALIGNOF(extFloat80_t);
    info.extf80_signif_offset = offsetof(extFloat80_t, signif);
    info.extf80_signexp_offset = offsetof(extFloat80_t, signExp);
    info.f32_size = sizeof(float32_t);
    info.f64_size = sizeof(float64_t);
    info.f128_size = sizeof(float128_t);
    return info;
}
