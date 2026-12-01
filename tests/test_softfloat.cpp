// funacan - SoftFloat 3e integration tests.
// Copyright (C) 2026 Grgo Ružičanin and funacan contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// These tests exercise the SoftFloat 3e configuration used by Musashi's FPU
// integration: the 8086 specialization, 80-bit extended precision, the four
// 680x0 rounding modes, and the exception flag contract.

#include <cstddef>
#include <cstdint>
#include <cstdio>

#include "softfloat_abi.h"

namespace {

// The public types are passed by value across the C boundary.  Their size
// and alignment are ABI-dependent: extFloat80_t is 12 bytes on i386 and 16
// bytes on ABIs that align uint64_t to 8 bytes.  Check the layout properties
// that the library and its consumers actually depend on rather than a fixed
// size.
static_assert(sizeof(float32_t) == 4, "float32_t must be 4 bytes");
static_assert(sizeof(float64_t) == 8, "float64_t must be 8 bytes");
static_assert(sizeof(float128_t) == 16, "float128_t must be 16 bytes");
static_assert(alignof(extFloat80_t) == alignof(uint64_t),
              "extFloat80_t alignment must match uint64_t");
#if defined(LITTLEENDIAN)
static_assert(offsetof(extFloat80_t, signif) == 0,
              "little-endian extFloat80 significand comes first");
static_assert(offsetof(extFloat80_t, signExp) == sizeof(uint64_t),
              "little-endian extFloat80 exponent follows the significand");
static_assert(sizeof(extFloat80_t) ==
                  ((offsetof(extFloat80_t, signExp) + sizeof(uint16_t) +
                    alignof(extFloat80_t) - 1) / alignof(extFloat80_t)) *
                      alignof(extFloat80_t),
              "extFloat80_t size is the aligned end of its last field");
#else
static_assert(offsetof(extFloat80_t, signExp) == 0,
              "big-endian extFloat80 exponent comes first");
static_assert(offsetof(extFloat80_t, signif) == alignof(uint64_t),
              "big-endian extFloat80 significand follows aligned padding");
static_assert(sizeof(extFloat80_t) ==
                  ((offsetof(extFloat80_t, signif) + sizeof(uint64_t) +
                    alignof(extFloat80_t) - 1) / alignof(extFloat80_t)) *
                      alignof(extFloat80_t),
              "extFloat80_t size is the aligned end of its last field");
#endif

int failures = 0;
int checks = 0;

void check(bool condition, const char *message) {
    ++checks;
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        ++failures;
    }
}

void test_abi() {
    const SoftFloatAbiInfo c = softfloat_abi_from_c();
    const SoftFloatAbiInfo cpp = softfloat_abi_from_cpp();

    check(c.extf80_size == cpp.extf80_size, "C/C++ extFloat80_t size agree");
    check(c.extf80_align == cpp.extf80_align, "C/C++ extFloat80_t alignment agree");
    check(c.extf80_signif_offset == cpp.extf80_signif_offset,
          "C/C++ extFloat80_t signif offset agree");
    check(c.extf80_signexp_offset == cpp.extf80_signexp_offset,
          "C/C++ extFloat80_t signExp offset agree");
    check(c.f32_size == cpp.f32_size, "C/C++ float32_t size agree");
    check(c.f64_size == cpp.f64_size, "C/C++ float64_t size agree");
    check(c.f128_size == cpp.f128_size, "C/C++ float128_t size agree");
    check(c.extf80_size >= c.extf80_signexp_offset + sizeof(uint16_t),
          "extFloat80_t contains the complete signExp field");
    check(c.extf80_size % c.extf80_align == 0,
          "extFloat80_t size is a multiple of its alignment");
}

extFloat80_t ext(uint16_t sign_exp, uint64_t significand) {
    extFloat80_t value;
    value.signExp = sign_exp;
    value.signif = significand;
    return value;
}

bool same(extFloat80_t a, extFloat80_t b) {
    return a.signExp == b.signExp && a.signif == b.signif;
}

constexpr uint16_t ONE = 0x3FFF;
constexpr uint16_t TWO = 0x4000;
constexpr uint16_t FOUR = 0x4001;
constexpr uint64_t HALF = UINT64_C(0x8000000000000000);
constexpr uint64_t THREE_QUARTERS = UINT64_C(0xC000000000000000);
constexpr uint64_t FIVE_EIGHTHS = UINT64_C(0xA000000000000000);

void test_arithmetic() {
    softfloat_roundingMode = softfloat_round_near_even;
    softfloat_exceptionFlags = 0;

    check(same(extF80_add(ext(ONE, THREE_QUARTERS), ext(TWO, FIVE_EIGHTHS)),
               ext(FOUR, HALF)), "1.5 + 2.5 == 4.0");
    check(same(extF80_sub(ext(FOUR, HALF), ext(TWO, FIVE_EIGHTHS)),
               ext(ONE, THREE_QUARTERS)), "4.0 - 2.5 == 1.5");
    check(same(extF80_mul(ext(ONE, THREE_QUARTERS), ext(TWO, HALF)),
               ext(TWO, THREE_QUARTERS)), "1.5 * 2.0 == 3.0");
    check(same(extF80_div(ext(FOUR, FIVE_EIGHTHS), ext(TWO, HALF)),
               ext(TWO, FIVE_EIGHTHS)), "5.0 / 2.0 == 2.5");
    check(same(extF80_rem(ext(FOUR, FIVE_EIGHTHS), ext(TWO, HALF)),
               ext(ONE, HALF)), "5.0 rem 2.0 == 1.0");
    check(same(extF80_sqrt(ext(FOUR, HALF)), ext(TWO, HALF)),
          "sqrt(4.0) == 2.0");

    // 64-bit significand precision: 1.0 + 2^-63 must set the low bit.
    const extFloat80_t two_to_minus_63 = ext(0x3FC0, HALF);
    check(same(extF80_add(ext(ONE, HALF), two_to_minus_63),
               ext(ONE, HALF | 1)),
          "extended precision retains 1.0 + 2^-63");

    check(extF80_eq(ext(ONE, HALF), ext(ONE, HALF)), "1.0 == 1.0");
    check(extF80_lt(ext(ONE, HALF), ext(TWO, HALF)), "1.0 < 2.0");
    check(extF80_le(ext(ONE, HALF), ext(ONE, HALF)), "1.0 <= 1.0");
}

void test_rounding_modes() {
    const extFloat80_t two_and_a_half = ext(TWO, FIVE_EIGHTHS);
    const extFloat80_t minus_two_and_a_half = ext(0xC000, FIVE_EIGHTHS);

    softfloat_exceptionFlags = 0;
    softfloat_roundingMode = softfloat_round_near_even;
    check(extF80_to_i32(two_and_a_half, softfloat_roundingMode, true) == 2,
          "2.5 -> nearest even is 2");
    check(extF80_to_i32(minus_two_and_a_half, softfloat_roundingMode, true) == -2,
          "-2.5 -> nearest even is -2");

    softfloat_roundingMode = softfloat_round_minMag;
    check(extF80_to_i32(minus_two_and_a_half, softfloat_roundingMode, true) == -2,
          "-2.5 -> toward zero is -2");

    softfloat_roundingMode = softfloat_round_min;
    check(extF80_to_i32(minus_two_and_a_half, softfloat_roundingMode, true) == -3,
          "-2.5 -> toward -inf is -3");

    softfloat_roundingMode = softfloat_round_max;
    check(extF80_to_i32(two_and_a_half, softfloat_roundingMode, true) == 3,
          "2.5 -> toward +inf is 3");

    // 1.0 + 2^-64 is exactly halfway between two adjacent extended values.
    const extFloat80_t one = ext(ONE, HALF);
    const extFloat80_t half_ulp = ext(0x3FBF, HALF);

    softfloat_roundingMode = softfloat_round_near_even;
    check(same(extF80_add(one, half_ulp), one),
          "near-even rounds a half-ulp tie down to an even significand");

    softfloat_roundingMode = softfloat_round_max;
    check(same(extF80_add(one, half_ulp), ext(ONE, HALF | 1)),
          "toward +inf rounds a half-ulp tie up");

    softfloat_roundingMode = softfloat_round_min;
    check(same(extF80_add(one, half_ulp), one),
          "toward -inf rounds a positive half-ulp tie down");

    softfloat_roundingMode = softfloat_round_near_even;
}

void test_conversions() {
    softfloat_roundingMode = softfloat_round_near_even;
    softfloat_exceptionFlags = 0;

    check(same(i32_to_extF80(7), ext(0x4001, UINT64_C(0xE000000000000000))),
          "int32 7 converts to extended 7.0");

    const extFloat80_t one_and_a_half = ext(ONE, THREE_QUARTERS);
    check(extF80_to_f64(one_and_a_half).v ==
              UINT64_C(0x3FF8000000000000),
          "1.5 converts to float64");
    check(extF80_to_f32(one_and_a_half).v == UINT32_C(0x3FC00000),
          "1.5 converts to float32");

    const float64_t third = extF80_to_f64(extF80_div(ext(ONE, HALF),
                                                     ext(TWO, THREE_QUARTERS)));
    check(third.v == UINT64_C(0x3FD5555555555555), "1.0 / 3.0 rounds to float64 1/3");

    const float64_t root_two = extF80_to_f64(extF80_sqrt(ext(TWO, HALF)));
    check(root_two.v == UINT64_C(0x3FF6A09E667F3BCD), "sqrt(2.0) rounds to float64 sqrt(2)");

    check(extF80_to_i32(ext(TWO, FIVE_EIGHTHS), softfloat_round_near_even, true) == 2,
          "extended 2.5 converts to int32");
}

void test_exceptions() {
    softfloat_exceptionFlags = 0;
    softfloat_roundingMode = softfloat_round_near_even;
    (void)extF80_to_i32(ext(TWO, FIVE_EIGHTHS), softfloat_roundingMode, true);
    check((softfloat_exceptionFlags & softfloat_flag_inexact) != 0,
          "inexact conversion raises the inexact flag");

    softfloat_exceptionFlags = 0;
    (void)extF80_div(ext(ONE, HALF), ext(0, 0));
    check((softfloat_exceptionFlags & softfloat_flag_infinite) != 0,
          "division by zero raises the infinite flag");

    softfloat_exceptionFlags = 0;
    (void)extF80_sqrt(ext(0xBFFF, HALF));
    check((softfloat_exceptionFlags & softfloat_flag_invalid) != 0,
          "sqrt of a negative value raises the invalid flag");

    // Signaling NaN: exponent all ones, integer bit set, quiet bit clear.
    check(extF80_isSignalingNaN(ext(0x7FFF, HALF | 1)),
          "signaling NaN is detected");
    check(!extF80_isSignalingNaN(ext(0x7FFF, UINT64_C(0xC000000000000000))),
          "quiet NaN is not signaling");
}

} // namespace

int main() {
    test_abi();
    test_arithmetic();
    test_rounding_modes();
    test_conversions();
    test_exceptions();
    if (failures != 0) {
        std::fprintf(stderr, "%d SoftFloat test(s) failed\n", failures);
        return 1;
    }
    std::printf("softfloat tests passed (%d checks)\n", checks);
    return 0;
}
