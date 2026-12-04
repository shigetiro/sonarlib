// SPDX-License-Identifier: GPL-3.0-or-later
// GX's fog as the SDK computes it (fog.h): GXSetFog's, GXInitFogAdjTable's and GXSetFogRangeAdj's operations in the
// order of the console's object, each single-precision one as the console's instruction (sonar/legacy/fp.h), the
// shifts and the conversions to unsigned as its instructions and runtime make them, and the registers packed as its
// code packs them. The fields are read back from the registers as the hardware reads them.
#include <sonar/fmt/gx/fog.h>
#include <sonar/legacy/fp.h>

#include <cstring>

namespace {

uint32_t bits_of(float x) {
    uint32_t bits;
    std::memcpy(&bits, &x, sizeof bits);
    return bits;
}

float float_of(uint32_t bits) {
    float x;
    std::memcpy(&x, &bits, sizeof x);
    return x;
}

// The console's 1 << n as an int (slw): the count taken mod 64, 0 from 32.
int32_t shift_one(uint32_t n) {
    n &= 63;
    return n < 32 ? static_cast<int32_t>(1u << n) : 0;
}

// The runtime's conversion to unsigned (__cvt_fp2unsigned): 0 below 0, all ones from 2^32 and for a NaN.
uint32_t to_unsigned(double x) {
    if (x < 0.0)
        return 0;
    if (!(x < 4294967296.0))
        return 0xFFFFFFFFu;
    if (x < 2147483648.0)
        return static_cast<uint32_t>(static_cast<int32_t>(x));
    return static_cast<uint32_t>(static_cast<int32_t>(x - 2147483648.0)) + 0x80000000u;
}

// The game's math library's sqrtf, inlined in GXInitFogAdjTable: the estimate of 1 / sqrt(x), three of Newton's steps
// in double precision, x times the result rounded to single; x itself when it is not above 0.
float msl_sqrtf(float x) {
    if (!(x > 0.0f))
        return x;
    const double v = x;
    double guess = sl_fp_frsqrte(v);
    for (int i = 0; i < 3; ++i) {
        const double square = guess * guess;
        const double half = 0.5 * guess;
        guess = half * (3.0 - v * square);
    }
    return static_cast<float>(v * guess);
}

} // namespace

void sl_gx_fog_compute(uint32_t type, float startz, float endz, float nearz, float farz, sl_gx_fog* out) {
    if (!out)
        return;
    float a = 0.0f, b = 0.5f, c = 0.0f;
    if (farz != nearz && endz != startz) {
        const float depth = sl_fp_subs(farz, nearz);
        const float range = sl_fp_subs(endz, startz);
        const float product = sl_fp_muls(farz, nearz);
        b = sl_fp_divs(farz, depth);
        const float area = sl_fp_muls(depth, range);
        c = sl_fp_divs(startz, range);
        a = sl_fp_divs(product, area);
    }
    // B's mantissa, from 0.5 to 1, and exponent, unless B is not above 0; the exponent wraps as an unsigned.
    uint32_t exponent = 0;
    while (static_cast<double>(b) > 1.0) {
        b = sl_fp_muls(b, 0.5f);
        ++exponent;
    }
    while (b > 0.0f && static_cast<double>(b) < 0.5) {
        b = sl_fp_muls(b, 2.0f);
        --exponent;
    }
    const uint32_t shift = exponent + 1;
    const float magnitude = sl_fp_muls(8388638.0f, b);
    const float scaled_a = sl_fp_divs(a, static_cast<float>(shift_one(shift)));
    const uint32_t b_magnitude = to_unsigned(magnitude);
    // Each register's id in its top byte over its 24 bits. The type goes in from bit 21, so its fourth bit, the
    // projection's, falls in the id's byte and is cleared, and the projection bit, 20, is 0.
    out->registers[0] = 0xEE000000u | bits_of(scaled_a) >> 12;
    out->registers[1] = 0xEF000000u | (b_magnitude & 0xFFFFFFu);
    out->registers[2] = 0xF0000000u | (shift & 0xFFFFFFu);
    out->registers[3] = 0xF1000000u | (type << 21 & 0xF00000u) | bits_of(c) >> 12;
    out->a = float_of((out->registers[0] & 0xFFFFFu) << 12);
    out->b_magnitude = out->registers[1] & 0xFFFFFFu;
    out->b_shift = static_cast<uint8_t>(out->registers[2] & 31u);
    out->c = float_of((out->registers[3] & 0xFFFFFu) << 12);
    out->type = static_cast<uint8_t>((out->registers[3] >> 21 & 7u) | (out->registers[3] >> 20 & 1u) << 3);
}

void sl_gx_fog_range_table(uint16_t width, const float projection[4][4], uint16_t out[10]) {
    if (!projection || !out)
        return;
    const float (*m)[4] = projection;
    float near_z, side_x;
    if (0.0 == static_cast<double>(m[3][3])) { // perspective
        near_z = sl_fp_divs(m[2][3], sl_fp_subs(m[2][2], 1.0f));
        side_x = sl_fp_divs(sl_fp_muls(near_z, sl_fp_adds(1.0f, m[0][2])), m[0][0]);
    } else { // orthographic
        near_z = sl_fp_divs(sl_fp_adds(1.0f, m[2][3]), m[2][2]);
        side_x = sl_fp_divs(-sl_fp_subs(m[0][3], 1.0f), m[0][0]);
    }
    const float inverse_width = sl_fp_divs(2.0f, static_cast<float>(width));
    const float near_squared = sl_fp_muls(near_z, near_z);
    for (uint32_t i = 0; i < 10; ++i) {
        float x = static_cast<float>((i + 1) << 5);
        x = sl_fp_muls(x, inverse_width);
        x = sl_fp_muls(x, side_x);
        const float ratio = sl_fp_adds(1.0f, sl_fp_divs(sl_fp_muls(x, x), near_squared));
        out[i] = static_cast<uint16_t>(to_unsigned(sl_fp_muls(256.0f, msl_sqrtf(ratio))) & 0xFFFu);
    }
}

void sl_gx_fog_range_adjust(uint8_t enable, uint16_t center, const uint16_t table[10], sl_gx_fog_range* out) {
    if (!out)
        return;
    if (enable != 0 && table) {
        for (uint32_t i = 0; i < 5; ++i)
            out->registers[i] = (0xE9u + i) << 24 |
                                ((static_cast<uint32_t>(table[2 * i + 1]) << 12 | (table[2 * i] & 0xFFFu)) & 0xFFFFFFu);
    }
    // The center plus 342 with its bit 10 cleared, the enable's byte from bit 10.
    out->registers[5] =
        0xE8000000u | ((((center + 342u) & ~0x400u) | static_cast<uint32_t>(enable) << 10) & 0xFFFFFFu);
    for (uint32_t i = 0; i < 5; ++i) {
        out->k[2 * i] = static_cast<uint16_t>(out->registers[i] & 0xFFFu);
        out->k[2 * i + 1] = static_cast<uint16_t>(out->registers[i] >> 12 & 0xFFFu);
    }
    out->center = static_cast<int16_t>(static_cast<int32_t>(out->registers[5] & 0x3FFu) - 342);
    out->enabled = static_cast<uint8_t>(out->registers[5] >> 10 & 1u);
}
