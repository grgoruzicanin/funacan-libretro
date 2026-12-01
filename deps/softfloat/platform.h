/* SPDX-License-Identifier: BSD-3-Clause */
/*============================================================================

Build integration header for Berkeley SoftFloat Release 3e.

This file is a local addition for funacan; it is not part of the upstream
SoftFloat distribution.  The upstream sources themselves are unmodified.
See PROVENANCE.md.

=============================================================================*/

#ifndef FUNACAN_SOFTFLOAT_PLATFORM_H
#define FUNACAN_SOFTFLOAT_PLATFORM_H

/* All funacan targets are little-endian.  Keep the big-endian form for a
 * future port; struct extFloat80M depends on this choice. */
#if defined(__BYTE_ORDER__) && (__BYTE_ORDER__ == __ORDER_BIG_ENDIAN__)
#define BIGENDIAN 1
#else
#define LITTLEENDIAN 1
#endif

/* C99 inline semantics are available on every supported compiler. */
#ifdef __GNUC_STDC_INLINE__
#define INLINE inline
#else
#define INLINE extern inline
#endif

/* GCC/Clang builtins used by the upstream optional optimisations. */
#define SOFTFLOAT_BUILTIN_CLZ 1
#if defined(__SIZEOF_INT128__)
#define SOFTFLOAT_INTRINSIC_INT128 1
#endif

/* funacan always uses the 64-bit fast path.  Define it here as well as in
 * softfloat.mk so every consumer of m68kcpu.h sees the same type layout as
 * the compiled library. */
#ifndef SOFTFLOAT_FAST_INT64
#define SOFTFLOAT_FAST_INT64 1
#endif

#include "opts-GCC.h"

#endif /* FUNACAN_SOFTFLOAT_PLATFORM_H */
