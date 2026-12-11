// SPDX-License-Identifier: GPL-3.0-or-later
// The console's reciprocal estimates and its single-precision and fused arithmetic. Adapted from Dolphin
// (https://github.com/dolphin-emu/dolphin, commit 833d8c05, GPL-2.0-or-later): the hardware's estimate tables and
// ApproximateReciprocalSquareRoot and ApproximateReciprocal from Source/Core/Common/FloatUtils.cpp (copyright 2018
// Dolphin Emulator Project), and Force25Bit, the NI_ operations and the single conversions from
// Source/Core/Core/PowerPC/Interpreter/Interpreter_FPUtils.h (copyright 2009 Dolphin Emulator Project).
// The library's own definitions, which the header's inline forms call for their rare cases.
#define SONAR_LEGACY_FP_NO_INLINE
#include <sonar/legacy/fp.h>

#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>

namespace {

struct base_and_dec {
    int base;
    int dec;
};

constexpr base_and_dec frsqrte_table[32] = {
    {0x1a7e800, -0x568}, {0x17cb800, -0x4f3}, {0x1552800, -0x48d}, {0x130c000, -0x435}, {0x10f2000, -0x3e7},
    {0x0eff000, -0x3a2}, {0x0d2e000, -0x365}, {0x0b7c000, -0x32e}, {0x09e5000, -0x2fc}, {0x0867000, -0x2d0},
    {0x06ff000, -0x2a8}, {0x05ab800, -0x283}, {0x046a000, -0x261}, {0x0339800, -0x243}, {0x0218800, -0x226},
    {0x0105800, -0x20b}, {0x3ffa000, -0x7a4}, {0x3c29000, -0x700}, {0x38aa000, -0x670}, {0x3572000, -0x5f2},
    {0x3279000, -0x584}, {0x2fb7000, -0x524}, {0x2d26000, -0x4cc}, {0x2ac0000, -0x47e}, {0x2881000, -0x43a},
    {0x2665000, -0x3fa}, {0x2468000, -0x3c2}, {0x2287000, -0x38e}, {0x20c1000, -0x35e}, {0x1f12000, -0x332},
    {0x1d79000, -0x30a}, {0x1bf4000, -0x2e6},
};

constexpr base_and_dec fres_table[32] = {
    {0x7ff800, 0x3e1}, {0x783800, 0x3a7}, {0x70ea00, 0x371}, {0x6a0800, 0x340}, {0x638800, 0x313}, {0x5d6200, 0x2ea},
    {0x579000, 0x2c4}, {0x520800, 0x2a0}, {0x4cc800, 0x27f}, {0x47ca00, 0x261}, {0x430800, 0x245}, {0x3e8000, 0x22a},
    {0x3a2c00, 0x212}, {0x360800, 0x1fb}, {0x321400, 0x1e5}, {0x2e4a00, 0x1d1}, {0x2aa800, 0x1be}, {0x272c00, 0x1ac},
    {0x23d600, 0x19b}, {0x209e00, 0x18b}, {0x1d8800, 0x17c}, {0x1a9000, 0x16e}, {0x17ae00, 0x15b}, {0x14f800, 0x15b},
    {0x124400, 0x143}, {0x0fbe00, 0x143}, {0x0d3800, 0x12d}, {0x0ade00, 0x12d}, {0x088400, 0x11a}, {0x065000, 0x11a},
    {0x041c00, 0x108}, {0x020c00, 0x106},
};

constexpr int64_t frac_mask = (int64_t{1} << 52) - 1;
constexpr int64_t exp_mask = int64_t{0x7ff} << 52;
constexpr uint64_t sign_bit = uint64_t{1} << 63;
constexpr uint64_t quiet_bit = uint64_t{1} << 51;

double make_quiet(double x) { return std::bit_cast<double>(std::bit_cast<uint64_t>(x) | quiet_bit); }

// The default NaN, which an invalid operation returns.
constexpr double default_nan = std::numeric_limits<double>::quiet_NaN();

// The multiplier rounded to a 25-bit significand, half up whatever the rounding mode; a denormal rounds at the bit
// it would if normalized.
double force_25_bit(double d) {
    uint64_t bits = std::bit_cast<uint64_t>(d);
    const uint64_t exponent = bits & exp_mask;
    const uint64_t fraction = bits & frac_mask;
    if (exponent == 0 && fraction != 0) {
        int64_t keep = static_cast<int64_t>(0xFFFFFFFFF8000000ull);
        uint64_t round = 0x8000000;
        const int shift = std::countl_zero(fraction) - (63 - 52);
        keep >>= shift;
        round >>= shift;
        bits = (bits & static_cast<uint64_t>(keep)) + (bits & round);
    } else {
        bits = (bits & 0xFFFFFFFFF8000000ull) + (bits & 0x8000000);
    }
    return std::bit_cast<double>(bits);
}

// The first NaN operand quieted, or the default NaN for an invalid operation.
double nan_result(double a, double b) {
    if (std::isnan(a))
        return make_quiet(a);
    if (std::isnan(b))
        return make_quiet(b);
    return default_nan;
}

double add(double a, double b) {
    const double r = a + b;
    return std::isnan(r) ? nan_result(a, b) : r;
}

double sub(double a, double b) {
    const double r = a - b;
    return std::isnan(r) ? nan_result(a, b) : r;
}

double mul(double a, double c) {
    const double r = a * c;
    return std::isnan(r) ? nan_result(a, c) : r;
}

double div(double a, double b) {
    const double r = a / b;
    return std::isnan(r) ? nan_result(a, b) : r;
}

// A fused form's NaN: the first NaN operand quieted, in the order a, b, c, or the default NaN.
double fused_nan(double a, double b, double c) {
    if (std::isnan(a))
        return make_quiet(a);
    if (std::isnan(b))
        return make_quiet(b);
    if (std::isnan(c))
        return make_quiet(c);
    return default_nan;
}

// a * c + b (or - b) rounded so that rounding it to single gives the exactly rounded single. A double fma rounds
// once; when that lands on a tie for the single rounding, the error of the fma (from an error-free transformation)
// says which way the exact result lies, and the last bit moves toward it.
double fused_single(double a, double c, double b, bool subtract) {
    const double c_round = force_25_bit(c);
    const double b_sign = subtract ? -b : b;
    double r = std::fma(a, c_round, b_sign);
    const uint64_t r_bits = std::bit_cast<uint64_t>(r);
    constexpr uint64_t d_mask = 0x000000001fffffff; // the bits below a single's significand
    constexpr uint64_t even_tie = 0x0000000010000000;
    if ((r_bits & d_mask) == even_tie) {
        const double a_prime = b_sign - r;
        const double b_prime = r + a_prime;
        const double delta_a = std::fma(a, c_round, a_prime);
        const double delta_b = b_sign - b_prime;
        const double error = delta_a + delta_b;
        if (error != 0.0)
            r = std::bit_cast<double>((error > 0.0) == (r > 0.0) ? r_bits + 1 : r_bits - 1);
    }
    return std::isnan(r) ? fused_nan(a, b, c) : r;
}

// a * c + b (or - b) rounded once to double.
double fused_double(double a, double c, double b, bool subtract) {
#if defined(_arch_dreamcast) || defined(__DREAMCAST__)
    // Avoid 500-cycle software libm fma() emulation on 200 MHz SH-4 (-m4-single).
    const double r = a * c + (subtract ? -b : b);
    return std::isnan(r) ? fused_nan(a, b, c) : r;
#else
    const double r = std::fma(a, c, subtract ? -b : b);
    return std::isnan(r) ? fused_nan(a, b, c) : r;
#endif
}

float negate_unless_nan(float x) { return std::isnan(x) ? x : -x; }
double negate_unless_nan(double x) { return std::isnan(x) ? x : -x; }

} // namespace

extern "C" double sl_fp_frsqrte(double x) {
#if defined(__SH4__)
    float fx = static_cast<float>(x);
    if (fx > 0.0f) {
        __asm__("fsrra %0" : "+f"(fx));
        return static_cast<double>(fx);
    }
#endif
    const uint64_t bits = std::bit_cast<uint64_t>(x);
    int64_t mantissa = static_cast<int64_t>(bits) & frac_mask;
    int64_t exponent = static_cast<int64_t>(bits) & exp_mask;
    const bool negative = (bits & sign_bit) != 0;

    if (mantissa == 0 && exponent == 0)
        return negative ? -std::numeric_limits<double>::infinity() : std::numeric_limits<double>::infinity();
    if (exponent == exp_mask) {
        if (mantissa != 0)
            return make_quiet(x);
        return negative ? std::numeric_limits<double>::quiet_NaN() : 0.0;
    }
    if (negative)
        return std::numeric_limits<double>::quiet_NaN();

    if (exponent == 0) {
        // A denormal, normalized first.
        do {
            exponent -= int64_t{1} << 52;
            mantissa <<= 1;
        } while ((mantissa & (int64_t{1} << 52)) == 0);
        mantissa &= frac_mask;
        exponent += int64_t{1} << 52;
    }

    const int64_t exponent_lsb = exponent & (int64_t{1} << 52);
    exponent = ((int64_t{0x3ff} << 52) - ((exponent - (int64_t{0x3fe} << 52)) / 2)) & exp_mask;
    const int i = static_cast<int>((exponent_lsb | mantissa) >> 37);
    const base_and_dec& entry = frsqrte_table[i / 2048];
    const int64_t result = exponent | static_cast<int64_t>(entry.base + entry.dec * (i % 2048)) << 26;
    return std::bit_cast<double>(result);
}

extern "C" double sl_fp_fres(double x) {
    const uint64_t bits = std::bit_cast<uint64_t>(x);
    const int64_t mantissa = static_cast<int64_t>(bits) & frac_mask;
    int64_t exponent = static_cast<int64_t>(bits) & exp_mask;

    if (mantissa == 0 && exponent == 0)
        return std::copysign(std::numeric_limits<double>::infinity(), x);
    if (exponent == exp_mask)
        return mantissa == 0 ? std::copysign(0.0, x) : make_quiet(x);
    if (exponent < int64_t{895} << 52)
        return std::copysign(static_cast<double>(std::numeric_limits<float>::max()), x);
    if (exponent >= int64_t{1149} << 52)
        return std::copysign(0.0, x);

    exponent = (int64_t{0x7fd} << 52) - exponent;
    const int i = static_cast<int>(mantissa >> 37);
    const base_and_dec& entry = fres_table[i / 1024];
    const uint64_t result = (bits & sign_bit) | static_cast<uint64_t>(exponent) |
                            static_cast<uint64_t>(entry.base - (entry.dec * (i % 1024) + 1) / 2) << 29;
    return std::bit_cast<double>(result);
}

extern "C" float sl_fp_adds(double a, double b) { return static_cast<float>(add(a, b)); }

extern "C" float sl_fp_subs(double a, double b) { return static_cast<float>(sub(a, b)); }

extern "C" float sl_fp_muls(double a, double c) { return static_cast<float>(mul(a, force_25_bit(c))); }

extern "C" float sl_fp_divs(double a, double b) { return static_cast<float>(div(a, b)); }

extern "C" float sl_fp_madds(double a, double c, double b) { return static_cast<float>(fused_single(a, c, b, false)); }

extern "C" float sl_fp_msubs(double a, double c, double b) { return static_cast<float>(fused_single(a, c, b, true)); }

extern "C" float sl_fp_nmadds(double a, double c, double b) {
    return negate_unless_nan(static_cast<float>(fused_single(a, c, b, false)));
}

extern "C" float sl_fp_nmsubs(double a, double c, double b) {
    return negate_unless_nan(static_cast<float>(fused_single(a, c, b, true)));
}

extern "C" double sl_fp_madd(double a, double c, double b) { return fused_double(a, c, b, false); }

extern "C" double sl_fp_msub(double a, double c, double b) { return fused_double(a, c, b, true); }

extern "C" double sl_fp_nmadd(double a, double c, double b) { return negate_unless_nan(fused_double(a, c, b, false)); }

extern "C" double sl_fp_nmsub(double a, double c, double b) { return negate_unless_nan(fused_double(a, c, b, true)); }
