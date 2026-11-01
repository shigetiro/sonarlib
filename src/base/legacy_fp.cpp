// The console's reciprocal estimates. Adapted from Dolphin (https://github.com/dolphin-emu/dolphin, commit 833d8c05,
// GPL-2.0-or-later, copyright 2018 Dolphin Emulator Project): the hardware's estimate tables and
// ApproximateReciprocalSquareRoot and ApproximateReciprocal from Source/Core/Common/FloatUtils.cpp.
#include <sonar/legacy_fp.h>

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

} // namespace

extern "C" double sl_fp_frsqrte(double x) {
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
