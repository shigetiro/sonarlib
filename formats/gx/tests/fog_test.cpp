// SPDX-License-Identifier: GPL-3.0-or-later
// GX's fog (fog.h): bit for bit the SDK's GXSetFog, GXInitFogAdjTable and GXSetFogRangeAdj, transcribed below from the
// SDK's GXPixel.c as the oracle, statement for statement, with what the host does not do as the console does put in
// the console's way: its shifts (slw), its conversion to unsigned (__cvt_fp2unsigned) and its math library's sqrtf.
// The oracle runs on the host's floats, which are the console's but for the sign of the NaN an invalid operation
// makes, so where it makes a NaN the registers are compared without their sign bit, and the cases by hand below show
// the console's. A port with the SDK's own source compiles it as the oracle too (pre:burst's preburst_fog_sdk).
#include <sonar/fmt/gx/fog.h>
#include <sonar/legacy/fp.h>

#include "sl_test.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>

extern "C" int sl_test_gx_fog_c(void);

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

// The console's 1 << n (slw: the count mod 64, 0 from 32), where the host's is undefined from 32.
int32_t console_shift_one(uint32_t n) {
    n &= 63;
    return n < 32 ? static_cast<int32_t>(1u << n) : 0;
}

// The console's (u32) of a float, CodeWarrior's runtime's __cvt_fp2unsigned, where the host's is undefined out of
// range.
uint32_t console_u32(double x) {
    if (x < 0.0)
        return 0;
    if (!(x < 4294967296.0))
        return 0xFFFFFFFFu;
    if (x < 2147483648.0)
        return static_cast<uint32_t>(static_cast<int32_t>(x));
    return static_cast<uint32_t>(static_cast<int32_t>(x - 2147483648.0)) + 0x80000000u;
}

// The math library's sqrtf, from the SDK's math.h.
float msl_sqrtf(float x) {
    const double _half = .5;
    const double _three = 3.0;
    if (x > 0.0f) {
        double guess = sl_fp_frsqrte(static_cast<double>(x));
        guess = _half * guess * (_three - guess * guess * x);
        guess = _half * guess * (_three - guess * guess * x);
        guess = _half * guess * (_three - guess * guess * x);
        return static_cast<float>(x * guess);
    }
    return x;
}

// SET_REG_FIELD, which does not mask the value.
void set_field(uint32_t& reg, uint32_t size, uint32_t shift, uint32_t val) {
    reg = (reg & ~(((1u << size) - 1) << shift)) | (val << shift);
}

// GXSetFog, as GXPixel.c writes it: the five registers it writes, in order.
void sdk_set_fog(uint32_t type, float startz, float endz, float nearz, float farz, uint32_t out[4]) {
    uint32_t fog0, fog1, fog2, fog3;
    float A, B, B_mant, C, a, c;
    uint32_t B_expn, b_m, b_s, a_hex, c_hex;
    if (farz == nearz || endz == startz) {
        A = 0.0f;
        B = 0.5f;
        C = 0.0f;
    } else {
        A = (farz * nearz) / ((farz - nearz) * (endz - startz));
        B = farz / (farz - nearz);
        C = startz / (endz - startz);
    }
    B_mant = B;
    B_expn = 0;
    while (B_mant > 1.0) {
        B_mant *= 0.5f;
        B_expn++;
    }
    while (B_mant > 0.0f && B_mant < 0.5) {
        B_mant *= 2.0f;
        B_expn--;
    }
    a = A / static_cast<float>(console_shift_one(B_expn + 1));
    b_m = console_u32(static_cast<double>(8.388638e6f * B_mant));
    b_s = B_expn + 1;
    c = C;
    fog1 = 0;
    set_field(fog1, 24, 0, b_m);
    set_field(fog1, 8, 24, 0xEF);
    fog2 = 0;
    set_field(fog2, 5, 0, b_s);
    set_field(fog2, 8, 24, 0xF0);
    a_hex = bits_of(a);
    c_hex = bits_of(c);
    fog0 = 0;
    set_field(fog0, 11, 0, (a_hex >> 12) & 0x7FF);
    set_field(fog0, 8, 11, (a_hex >> 23) & 0xFF);
    set_field(fog0, 1, 19, (a_hex >> 31));
    set_field(fog0, 8, 24, 0xEE);
    fog3 = 0;
    set_field(fog3, 11, 0, (c_hex >> 12) & 0x7FF);
    set_field(fog3, 8, 11, (c_hex >> 23) & 0xFF);
    set_field(fog3, 1, 19, (c_hex >> 31));
    set_field(fog3, 1, 20, 0);
    set_field(fog3, 3, 21, type);
    set_field(fog3, 8, 24, 0xF1);
    out[0] = fog0, out[1] = fog1, out[2] = fog2, out[3] = fog3;
}

// GXInitFogAdjTable, as GXPixel.c writes it.
void sdk_fog_adj_table(uint16_t r[10], uint16_t width, const float projmtx[4][4]) {
    float xi, iw, rangeVal, nearZ, sideX;
    if (0.0 == projmtx[3][3]) {
        nearZ = projmtx[2][3] / (projmtx[2][2] - 1.0f);
        sideX = (nearZ * (1.0f + projmtx[0][2])) / projmtx[0][0];
    } else {
        nearZ = (1.0f + projmtx[2][3]) / projmtx[2][2];
        sideX = -(projmtx[0][3] - 1.0f) / projmtx[0][0];
    }
    iw = 2.0f / width;
    for (uint32_t i = 0; i < 10; i++) {
        xi = static_cast<float>((i + 1) << 5);
        xi *= iw;
        xi *= sideX;
        rangeVal = msl_sqrtf(1.0f + ((xi * xi) / (nearZ * nearZ)));
        r[i] = static_cast<uint16_t>(console_u32(static_cast<double>(256.0f * rangeVal)) & 0xFFF);
    }
}

// GXSetFogRangeAdj, as GXPixel.c writes it: the table's five registers when enabled, then the center's.
uint32_t sdk_fog_range_adj(uint8_t enable, uint16_t center, const uint16_t r[10], uint32_t out[6]) {
    uint32_t n = 0;
    if (enable) {
        for (uint32_t i = 0; i < 10; i += 2) {
            uint32_t range_adj = 0;
            set_field(range_adj, 12, 0, r[i]);
            set_field(range_adj, 12, 12, r[i + 1]);
            set_field(range_adj, 8, 24, (i >> 1) + 0xE9);
            out[n++] = range_adj;
        }
    }
    uint32_t range_c = 0;
    set_field(range_c, 10, 0, static_cast<uint32_t>(center + 342));
    set_field(range_c, 1, 10, enable);
    set_field(range_c, 8, 24, 0xE8);
    out[n++] = range_c;
    return n;
}

bool is_nan_register(uint32_t reg) { return std::isnan(float_of((reg & 0xFFFFFu) << 12)); }

// The fog's registers against the oracle's: equal, or, where the oracle made a NaN, equal but for the sign and a NaN
// both. Counts the NaN cases.
bool same_fog(const sl_gx_fog& got, const uint32_t want[4], uint32_t& nans) {
    for (int i = 0; i < 4; ++i) {
        if (got.registers[i] == want[i])
            continue;
        if ((i == 0 || i == 3) && is_nan_register(want[i]) && is_nan_register(got.registers[i]) &&
            (got.registers[i] & ~0x80000u) == (want[i] & ~0x80000u)) {
            ++nans;
            continue;
        }
        return false;
    }
    return true;
}

// The fields as the hardware reads the registers.
bool fields_read_registers(const sl_gx_fog& f) {
    return bits_of(f.a) == (f.registers[0] & 0xFFFFFu) << 12 && f.b_magnitude == (f.registers[1] & 0xFFFFFFu) &&
           f.b_shift == (f.registers[2] & 31u) && bits_of(f.c) == (f.registers[3] & 0xFFFFFu) << 12 &&
           f.type == ((f.registers[3] >> 21 & 7u) | (f.registers[3] >> 20 & 1u) << 3);
}

const float inf = std::numeric_limits<float>::infinity();
const float qnan = float_of(0x7FC00000u);
const float depths[] = {-1e6f, -10.0f, -1.0f,  -0.0f,   0.0f, 1e-40f, 1e-30f, 0.1f, 0.5f, 1.0f,
                        2.0f,  10.0f,  100.0f, 1000.0f, 1e6f, 1e30f,  inf,    -inf, qnan};

} // namespace

TEST_CASE("gx fog: GXSetFog's registers for every start, end, near and far, and every type") {
    uint32_t cases = 0, nans = 0, failed = 0;
    for (const float startz : depths)
        for (const float endz : depths)
            for (const float nearz : depths)
                for (const float farz : depths) {
                    sl_gx_fog got;
                    uint32_t want[4];
                    sl_gx_fog_compute(2, startz, endz, nearz, farz, &got);
                    sdk_set_fog(2, startz, endz, nearz, farz, want);
                    ++cases;
                    if (!same_fog(got, want, nans) || !fields_read_registers(got)) {
                        if (++failed < 10)
                            std::printf("differs at %g %g %g %g: %08x %08x %08x %08x, the SDK's %08x %08x %08x %08x\n",
                                        static_cast<double>(startz), static_cast<double>(endz),
                                        static_cast<double>(nearz), static_cast<double>(farz), got.registers[0],
                                        got.registers[1], got.registers[2], got.registers[3], want[0], want[1], want[2],
                                        want[3]);
                    }
                }
    std::printf("gx fog: %u cases, %u with a NaN the host makes\n", cases, nans);
    CHECK_EQ(failed, 0u);
    const uint32_t types[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 0xFF, 0xFFFFFFFFu};
    for (const uint32_t type : types) {
        sl_gx_fog got;
        uint32_t want[4], none = 0;
        sl_gx_fog_compute(type, 10.0f, 500.0f, 1.0f, 1000.0f, &got);
        sdk_set_fog(type, 10.0f, 500.0f, 1.0f, 1000.0f, want);
        CHECK(same_fog(got, want, none));
        CHECK(fields_read_registers(got));
        CHECK_EQ(got.type, type & 7u);
    }
}

TEST_CASE("gx fog: by hand, the registers of a plain fog, a shift past 31, and the console's NaNs") {
    sl_gx_fog f;
    // Near 1, far 2, start 0, end 1: A 2 and B 2, which is 1 shifted once, so a is 2 / 4.
    sl_gx_fog_compute(2, 0.0f, 1.0f, 1.0f, 2.0f, &f);
    CHECK_EQ(f.registers[0], 0xEE03F000u);
    CHECK_EQ(f.registers[1], 0xEF80001Eu); // 8388638
    CHECK_EQ(f.registers[2], 0xF0000002u);
    CHECK_EQ(f.registers[3], 0xF1400000u);
    CHECK_EQ(f.a, 0.5f);
    CHECK_EQ(f.b_shift, 2u);
    CHECK_EQ(f.c, 0.0f);
    CHECK_EQ(f.type, 2u);
    // Near -7, far 1: B 1/8, doubled twice, so the shift is -1, which slw takes as 63, giving 1 << 63 == 0 and a an
    // infinity; the register keeps 24 bits of the shift, of which the hardware reads 31.
    sl_gx_fog_compute(2, 0.0f, 1.0f, -7.0f, 1.0f, &f);
    CHECK_EQ(f.registers[0], 0xEE0FF800u);
    CHECK_EQ(f.registers[1], 0xEF40000Fu); // 4194319
    CHECK_EQ(f.registers[2], 0xF0FFFFFFu);
    CHECK_EQ(f.b_shift, 31u);
    CHECK(std::isinf(f.a));
    CHECK(f.a < 0.0f);
    // An infinite far: A and B are infinity over infinity, the console's default NaN, positive; B's magnitude is
    // the runtime's conversion of a NaN, all ones, of which the register keeps 24 bits.
    sl_gx_fog_compute(2, 0.0f, 1.0f, 1.0f, inf, &f);
    CHECK_EQ(f.registers[0], 0xEE07FC00u);
    CHECK_EQ(f.registers[1], 0xEFFFFFFFu);
    CHECK_EQ(f.registers[2], 0xF0000001u);
    // C from an infinite range: infinity over infinity, positive too.
    sl_gx_fog_compute(2, -inf, inf, 1.0f, 2.0f, &f);
    CHECK_EQ(f.registers[3], 0xF1400000u | 0x7FC00u);
    // A NaN far gives its own NaN through, sign and all.
    sl_gx_fog_compute(2, 0.0f, 1.0f, 1.0f, float_of(0xFFC00000u), &f);
    CHECK_EQ(f.registers[0], 0xEE0FFC00u);
    // Equal near and far, or equal start and end: A 0, B 0.5, C 0.
    sl_gx_fog_compute(4, 5.0f, 5.0f, 1.0f, 100.0f, &f);
    CHECK_EQ(f.registers[0], 0xEE000000u);
    CHECK_EQ(f.registers[1], 0xEF40000Fu); // 8388638 / 2
    CHECK_EQ(f.registers[2], 0xF0000001u);
    CHECK_EQ(f.registers[3], 0xF1800000u);
    // An orthographic type's projection bit falls in the id's byte: read as the perspective type.
    sl_gx_fog_compute(10, 0.0f, 1.0f, 1.0f, 2.0f, &f);
    CHECK_EQ(f.registers[3], 0xF1400000u);
    CHECK_EQ(f.type, 2u);
    sl_gx_fog_compute(2, 0.0f, 1.0f, 1.0f, 2.0f, nullptr);
}

TEST_CASE("gx fog: GXInitFogAdjTable's table for every width and projection") {
    const uint16_t widths[] = {0, 1, 2, 63, 64, 320, 512, 608, 640, 641, 1000, 65535};
    const float m00s[] = {-2.0f, -0.0f, 0.0f, 1e-30f, 0.001f, 0.5f, 1.0f, 1.7f, 2.0f, 100.0f, inf, qnan};
    const float ms[] = {-1e6f, -2.0f, -1.0f, -0.5f, -0.0f, 0.0f, 0.5f, 1.0f, 2.0f, 1e6f, inf, qnan};
    const float m33s[] = {0.0f, -0.0f, 1.0f, qnan};
    uint32_t cases = 0, failed = 0;
    for (const float m33 : m33s)
        for (const float m00 : m00s)
            for (const float m02 : ms)
                for (const float m22 : ms)
                    for (const float m23 : ms) {
                        // m[0][2] is the perspective's and m[0][3] the orthographic's: both are given the value.
                        const float m[4][4] = {
                            {m00, 0, m02, m02}, {0, 1, 0, 0}, {0, 0, m22, m23}, {0, 0, m33 == 0.0f ? -1.0f : 0, m33}};
                        for (const uint16_t width : widths) {
                            uint16_t got[10], want[10];
                            sl_gx_fog_range_table(width, m, got);
                            sdk_fog_adj_table(want, width, m);
                            ++cases;
                            if (std::memcmp(got, want, sizeof got) != 0 && ++failed < 10)
                                std::printf("differs at width %u m00 %g m02 %g m22 %g m23 %g m33 %g\n", width,
                                            static_cast<double>(m00), static_cast<double>(m02),
                                            static_cast<double>(m22), static_cast<double>(m23),
                                            static_cast<double>(m33));
                        }
                    }
    std::printf("gx fog: %u tables\n", cases);
    CHECK_EQ(failed, 0u);
}

TEST_CASE("gx fog: by hand, the table of a 90 degree view, a width of 0, and entries at and past 2^32") {
    uint16_t r[10];
    // Near 1, side 1, 512 wide: 256 times sqrt(1 + ((i + 1) / 8)^2), whole.
    const float persp[4][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, -1.0f, -2.0f}, {0, 0, -1.0f, 0}};
    const uint16_t want[10] = {257, 263, 273, 286, 301, 320, 340, 362, 385, 409};
    sl_gx_fog_range_table(512, persp, r);
    CHECK(std::memcmp(r, want, sizeof r) == 0);
    const float ortho[4][4] = {{2.0f, 0, 0, -1.0f}, {0, 1, 0, 0}, {0, 0, 1.0f, 0}, {0, 0, 0, 1.0f}};
    sl_gx_fog_range_table(512, ortho, r);
    CHECK(std::memcmp(r, want, sizeof r) == 0);
    // A width of 0: 2 / 0 is infinite, and so is every ratio, whose root the math library's Newton steps make a NaN;
    // the runtime converts a NaN to all ones.
    sl_gx_fog_range_table(0, persp, r);
    for (const uint16_t k : r)
        CHECK_EQ(k, 0xFFFu);
    // Side 2^26: the first entry is 256 times 2^23, 2^31, which converts to 0x80000000 and keeps 0; the next are
    // 2^32 and past, which convert to all ones (the host's conversion would give 0).
    const float wide[4][4] = {{std::ldexp(1.0f, -26), 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1.0f, 0}, {0, 0, 0, 1.0f}};
    sl_gx_fog_range_table(512, wide, r);
    CHECK_EQ(r[0], 0u);
    for (int i = 1; i < 10; ++i)
        CHECK_EQ(r[i], 0xFFFu);
    // A NaN near (0 / 0): every entry all ones.
    const float none[4][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1.0f, 0}, {0, 0, -1.0f, 0}};
    sl_gx_fog_range_table(512, none, r);
    for (const uint16_t k : r)
        CHECK_EQ(k, 0xFFFu);
    sl_gx_fog_range_table(512, nullptr, r);
    sl_gx_fog_range_table(512, persp, nullptr);
}

TEST_CASE("gx fog: GXSetFogRangeAdj's registers for every enable and center") {
    const uint16_t table[10] = {0x101, 0x1FFF, 0xF123, 0x0, 0xFFF, 0x800, 0x7FF, 0xABC, 0xFFFF, 0x1000};
    const uint16_t centers[] = {0, 1, 0xA0, 0x140, 341, 342, 681, 682, 1023, 1024, 0x8000, 65535};
    const uint8_t enables[] = {0, 1, 2, 3, 0x80, 0xFF};
    for (const uint8_t enable : enables)
        for (const uint16_t center : centers) {
            sl_gx_fog_range got{};
            for (int i = 0; i < 5; ++i)
                got.registers[i] = 0xE9000000u + static_cast<uint32_t>(i) * 0x01000000u + 0x123456u;
            const sl_gx_fog_range before = got;
            uint32_t want[6];
            const uint32_t n = sdk_fog_range_adj(enable, center, table, want);
            sl_gx_fog_range_adjust(enable, center, table, &got);
            if (enable != 0) {
                CHECK_EQ(n, 6u);
                for (int i = 0; i < 6; ++i)
                    CHECK_EQ(got.registers[i], want[i]);
            } else {
                CHECK_EQ(n, 1u);
                CHECK(std::memcmp(got.registers, before.registers, 5 * sizeof(uint32_t)) == 0);
                CHECK_EQ(got.registers[5], want[0]);
            }
            // The fields as the hardware reads the registers.
            for (int i = 0; i < 5; ++i) {
                CHECK_EQ(got.k[2 * i], got.registers[i] & 0xFFFu);
                CHECK_EQ(got.k[2 * i + 1], got.registers[i] >> 12 & 0xFFFu);
            }
            CHECK_EQ(got.center, static_cast<int32_t>(got.registers[5] & 0x3FFu) - 342);
            CHECK_EQ(got.enabled, got.registers[5] >> 10 & 1u);
        }
}

TEST_CASE("gx fog: by hand, the game's centers, the center's wrap and the enable's bit 0") {
    const uint16_t table[10] = {257, 263, 273, 286, 301, 320, 340, 362, 385, 409};
    sl_gx_fog_range f{};
    sl_gx_fog_range_adjust(1, 0xA0, table, &f);
    CHECK_EQ(f.registers[0], 0xE9000000u | 263u << 12 | 257u);
    CHECK_EQ(f.registers[4], 0xED000000u | 409u << 12 | 385u);
    CHECK_EQ(f.registers[5], 0xE80005F6u);
    CHECK_EQ(f.center, 160);
    CHECK_EQ(f.enabled, 1u);
    CHECK(std::memcmp(f.k, table, sizeof table) == 0);
    sl_gx_fog_range_adjust(1, 0x140, table, &f);
    CHECK_EQ(f.registers[5], 0xE8000696u);
    CHECK_EQ(f.center, 320);
    // 681 + 342 is 1023, the last center; 682 wraps to bit 10, which the enable's bit replaces: -342.
    sl_gx_fog_range_adjust(1, 681, table, &f);
    CHECK_EQ(f.center, 681);
    sl_gx_fog_range_adjust(0, 682, table, &f);
    CHECK_EQ(f.center, -342);
    CHECK_EQ(f.enabled, 0u);
    CHECK(std::memcmp(f.k, table, sizeof table) == 0); // kept from before
    // An enable of 2 writes the table but leaves bit 10 clear: off on the hardware.
    const uint16_t other[10] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
    sl_gx_fog_range_adjust(2, 0xA0, other, &f);
    CHECK_EQ(f.enabled, 0u);
    CHECK(std::memcmp(f.k, other, sizeof other) == 0);
    sl_gx_fog_range_adjust(1, 0xA0, nullptr, &f); // no table: its registers kept
    CHECK(std::memcmp(f.k, other, sizeof other) == 0);
    CHECK_EQ(f.enabled, 1u);
    sl_gx_fog_range_adjust(1, 0xA0, table, nullptr);
}

TEST_CASE("gx fog: the header is C") { CHECK_EQ(sl_test_gx_fog_c(), 0); }
