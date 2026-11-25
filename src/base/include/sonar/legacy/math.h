// SPDX-License-Identifier: GPL-3.0-or-later
/* The console's paired-single registers and instructions in C, for a port's C fallbacks of paired-single assembly.
   Each function is one instruction with its operands in the assembly's order (frD = op(frA, frC, frB)), so a
   fallback reads line for line against the assembly it replaces; the arithmetic is sonar/legacy/fp.h's. A port writes
   its fallbacks in its own tree: sonarlib holds no copy of the console's libraries. Also the integer divides, whose
   results the console defines where C does not, and the rotates. Valid C11 and C++20. Any thread. */
#ifndef SONAR_LEGACY_MATH_H
#define SONAR_LEGACY_MATH_H

#include <sonar/legacy/fp.h>

#include <stdint.h>
#include <string.h>

SL_EXTERN_C_BEGIN

/* A floating-point register: its two paired-single lanes, of which ps0 is also its scalar value. */
typedef struct sl_ps {
    double ps0;
    double ps1;
} sl_ps;

static inline sl_ps sl_ps_make(double ps0, double ps1) {
    sl_ps r;
    r.ps0 = ps0;
    r.ps1 = ps1;
    return r;
}

/* A register that lfs or a scalar single instruction (fadds, fmuls, fmadds, fres and the others) wrote: the value in
   both lanes. A double instruction (fmr, frsqrte, fadd) writes ps0 alone. A fallback takes a float argument as a
   filled register, since only ps0 of it is ever defined. */
static inline sl_ps sl_ps_fill(double x) { return sl_ps_make(x, x); }

/* lfs and stfs: one single at p. */
static inline double sl_fp_lfs(const float* p) {
    uint32_t bits;
    memcpy(&bits, p, sizeof bits);
    return sl_fp_load_single(bits);
}

static inline void sl_fp_stfs(float* p, double x) {
    const uint32_t bits = sl_fp_store_single(x);
    memcpy(p, &bits, sizeof bits);
}

/* psq_l and psq_st with an unscaled float quantization, as the SDK's qr0 is: w = 0 moves two singles at p, w = 1
   moves one, and loads 1.0 into ps1. */
static inline sl_ps sl_ps_load(const float* p) {
    uint32_t bits[2];
    memcpy(bits, p, sizeof bits);
    return sl_ps_make(sl_fp_load_single(bits[0]), sl_fp_load_single(bits[1]));
}

static inline sl_ps sl_ps_load1(const float* p) {
    uint32_t bits;
    memcpy(&bits, p, sizeof bits);
    return sl_ps_make(sl_fp_load_single(bits), 1.0);
}

static inline void sl_ps_store(float* p, sl_ps v) {
    const uint32_t bits[2] = {sl_fp_store_single_ftz(v.ps0), sl_fp_store_single_ftz(v.ps1)};
    memcpy(p, bits, sizeof bits);
}

static inline void sl_ps_store1(float* p, sl_ps v) {
    const uint32_t bits = sl_fp_store_single_ftz(v.ps0);
    memcpy(p, &bits, sizeof bits);
}

/* One lane of psq_l and psq_st with an integer quantization, as OSInitFastCast's qr2 to qr5 (u8, u16, s8, s16) are.
   scale is the GQR's 6-bit scale field as a signed value, -32 to 31. A load gives the integer times 2^-scale as a
   single. A store gives the register as a single times 2^scale, clamped to [lo, hi] and truncated toward zero, and
   0 for a NaN, as Dolphin's interpreter stores one on x86. */
static inline float sl_ps_detail_quant_scale(int scale) {
    const uint32_t bits = (uint32_t)(127 + scale) << 23;
    float f;
    memcpy(&f, &bits, sizeof f);
    return f;
}

static inline double sl_ps_dequantize(int32_t v, int scale) { return (float)v * sl_ps_detail_quant_scale(-scale); }

static inline int32_t sl_ps_quantize(double x, int scale, int32_t lo, int32_t hi) {
    const float f = (float)x * sl_ps_detail_quant_scale(scale);
    if (f != f)
        return 0;
    if (f <= (float)lo)
        return lo;
    if (f >= (float)hi)
        return hi;
    return (int32_t)f;
}

/* A GQR's 6-bit scale field as the signed value it holds. */
static inline int sl_ps_detail_gqr_scale(uint32_t field) { return (int)((field & 0x3f) ^ 0x20) - 0x20; }

static inline double sl_ps_detail_load_int(const unsigned char* p, uint32_t type, int scale) {
    switch (type) {
    case 4: return sl_ps_dequantize(p[0], scale);
    case 5: {
        uint16_t v;
        memcpy(&v, p, sizeof v);
        return sl_ps_dequantize(v, scale);
    }
    case 6: {
        int8_t v;
        memcpy(&v, p, sizeof v);
        return sl_ps_dequantize(v, scale);
    }
    default: {
        int16_t v;
        memcpy(&v, p, sizeof v);
        return sl_ps_dequantize(v, scale);
    }
    }
}

static inline void sl_ps_detail_store_int(unsigned char* p, double x, uint32_t type, int scale) {
    switch (type) {
    case 4: p[0] = (uint8_t)sl_ps_quantize(x, scale, 0, UINT8_MAX); break;
    case 5: {
        const uint16_t v = (uint16_t)sl_ps_quantize(x, scale, 0, UINT16_MAX);
        memcpy(p, &v, sizeof v);
        break;
    }
    case 6: {
        const int8_t v = (int8_t)sl_ps_quantize(x, scale, INT8_MIN, INT8_MAX);
        memcpy(p, &v, sizeof v);
        break;
    }
    default: {
        const int16_t v = (int16_t)sl_ps_quantize(x, scale, INT16_MIN, INT16_MAX);
        memcpy(p, &v, sizeof v);
        break;
    }
    }
}

/* psq_l and psq_st with a GQR's value, decoded as the hardware decodes it. A load reads the load half's type (bits
   16 to 18, counted from the least significant) and scale (bits 24 to 29), a store the store half's (bits 0 to 2
   and 8 to 13). Type 4 is u8, 5 u16, 6 s8 and 7 s16, through sl_ps_dequantize and sl_ps_quantize with the type's
   range, so a load multiplies by 2^-scale and a store by 2^scale. Any other type is a float, as sl_ps_load and
   sl_ps_store move it, the scale unused; 1 to 3 are undefined on the hardware, and floats here as in Dolphin. w = 1
   moves one value, and a load sets ps1 to 1.0. Integers are read and written in the host's byte order, as the importer
   leaves the game's data. A fallback keeps a GQR it sets in a local named for it, such as gqr1, and uses sl_ps_load and
   its relatives for qr0. */
static inline sl_ps sl_ps_psq_l(const void* p, int w, uint32_t gqr) {
    const uint32_t type = (gqr >> 16) & 7;
    if (type < 4)
        return w ? sl_ps_load1((const float*)p) : sl_ps_load((const float*)p);
    const int scale = sl_ps_detail_gqr_scale(gqr >> 24);
    const unsigned char* bytes = (const unsigned char*)p;
    const double ps0 = sl_ps_detail_load_int(bytes, type, scale);
    return sl_ps_make(ps0, w ? 1.0 : sl_ps_detail_load_int(bytes + ((type & 1) ? 2 : 1), type, scale));
}

static inline void sl_ps_psq_st(void* p, sl_ps v, int w, uint32_t gqr) {
    const uint32_t type = gqr & 7;
    if (type < 4) {
        if (w)
            sl_ps_store1((float*)p, v);
        else
            sl_ps_store((float*)p, v);
        return;
    }
    const int scale = sl_ps_detail_gqr_scale(gqr >> 8);
    unsigned char* bytes = (unsigned char*)p;
    sl_ps_detail_store_int(bytes, v.ps0, type, scale);
    if (!w)
        sl_ps_detail_store_int(bytes + ((type & 1) ? 2 : 1), v.ps1, type, scale);
}

/* The address d(r) of a load or a store, as a float*. Animal Crossing's vec.c defines it for itself as PS_EA. */
#define SL_PS_EA(r, d) ((float*)((char*)(r) + (d)))

/* The moves, which keep each lane's bits. */
static inline sl_ps sl_ps_merge00(sl_ps a, sl_ps b) { return sl_ps_make(a.ps0, b.ps0); }
static inline sl_ps sl_ps_merge01(sl_ps a, sl_ps b) { return sl_ps_make(a.ps0, b.ps1); }
static inline sl_ps sl_ps_merge10(sl_ps a, sl_ps b) { return sl_ps_make(a.ps1, b.ps0); }
static inline sl_ps sl_ps_merge11(sl_ps a, sl_ps b) { return sl_ps_make(a.ps1, b.ps1); }

/* ps_sel: c where a >= -0.0, b elsewhere, lane by lane; a NaN in a selects b. */
static inline sl_ps sl_ps_sel(sl_ps a, sl_ps c, sl_ps b) {
    return sl_ps_make(a.ps0 >= -0.0 ? c.ps0 : b.ps0, a.ps1 >= -0.0 ? c.ps1 : b.ps1);
}

static inline double sl_ps_detail_sign_op(double x, uint64_t clear, uint64_t flip) {
    uint64_t bits;
    memcpy(&bits, &x, sizeof bits);
    bits = (bits & ~clear) ^ flip;
    memcpy(&x, &bits, sizeof x);
    return x;
}

/* ps_neg, ps_abs and ps_nabs: the sign bits alone, NaNs included. */
static inline sl_ps sl_ps_neg(sl_ps b) {
    return sl_ps_make(sl_ps_detail_sign_op(b.ps0, 0, 1ull << 63), sl_ps_detail_sign_op(b.ps1, 0, 1ull << 63));
}

static inline sl_ps sl_ps_abs(sl_ps b) {
    return sl_ps_make(sl_ps_detail_sign_op(b.ps0, 1ull << 63, 0), sl_ps_detail_sign_op(b.ps1, 1ull << 63, 0));
}

static inline sl_ps sl_ps_nabs(sl_ps b) {
    return sl_ps_make(sl_ps_detail_sign_op(b.ps0, 1ull << 63, 1ull << 63),
                      sl_ps_detail_sign_op(b.ps1, 1ull << 63, 1ull << 63));
}

/* The arithmetic, lane by lane. */
static inline sl_ps sl_ps_add(sl_ps a, sl_ps b) {
    return sl_ps_make(sl_fp_adds(a.ps0, b.ps0), sl_fp_adds(a.ps1, b.ps1));
}
static inline sl_ps sl_ps_sub(sl_ps a, sl_ps b) {
    return sl_ps_make(sl_fp_subs(a.ps0, b.ps0), sl_fp_subs(a.ps1, b.ps1));
}
static inline sl_ps sl_ps_mul(sl_ps a, sl_ps c) {
    return sl_ps_make(sl_fp_muls(a.ps0, c.ps0), sl_fp_muls(a.ps1, c.ps1));
}
static inline sl_ps sl_ps_div(sl_ps a, sl_ps b) {
    return sl_ps_make(sl_fp_divs(a.ps0, b.ps0), sl_fp_divs(a.ps1, b.ps1));
}

static inline sl_ps sl_ps_madd(sl_ps a, sl_ps c, sl_ps b) {
    return sl_ps_make(sl_fp_madds(a.ps0, c.ps0, b.ps0), sl_fp_madds(a.ps1, c.ps1, b.ps1));
}

static inline sl_ps sl_ps_msub(sl_ps a, sl_ps c, sl_ps b) {
    return sl_ps_make(sl_fp_msubs(a.ps0, c.ps0, b.ps0), sl_fp_msubs(a.ps1, c.ps1, b.ps1));
}

static inline sl_ps sl_ps_nmadd(sl_ps a, sl_ps c, sl_ps b) {
    return sl_ps_make(sl_fp_nmadds(a.ps0, c.ps0, b.ps0), sl_fp_nmadds(a.ps1, c.ps1, b.ps1));
}

static inline sl_ps sl_ps_nmsub(sl_ps a, sl_ps c, sl_ps b) {
    return sl_ps_make(sl_fp_nmsubs(a.ps0, c.ps0, b.ps0), sl_fp_nmsubs(a.ps1, c.ps1, b.ps1));
}

/* ps_muls0 and ps_muls1, ps_madds0 and ps_madds1: both lanes of a by one lane of c. */
static inline sl_ps sl_ps_muls0(sl_ps a, sl_ps c) {
    return sl_ps_make(sl_fp_muls(a.ps0, c.ps0), sl_fp_muls(a.ps1, c.ps0));
}
static inline sl_ps sl_ps_muls1(sl_ps a, sl_ps c) {
    return sl_ps_make(sl_fp_muls(a.ps0, c.ps1), sl_fp_muls(a.ps1, c.ps1));
}

static inline sl_ps sl_ps_madds0(sl_ps a, sl_ps c, sl_ps b) {
    return sl_ps_make(sl_fp_madds(a.ps0, c.ps0, b.ps0), sl_fp_madds(a.ps1, c.ps0, b.ps1));
}

static inline sl_ps sl_ps_madds1(sl_ps a, sl_ps c, sl_ps b) {
    return sl_ps_make(sl_fp_madds(a.ps0, c.ps1, b.ps0), sl_fp_madds(a.ps1, c.ps1, b.ps1));
}

/* ps_sum0: a.ps0 + b.ps1 into ps0, and c.ps1 rounded to single into ps1. ps_sum1: c.ps0 rounded into ps0, and the
   same sum into ps1. */
static inline sl_ps sl_ps_sum0(sl_ps a, sl_ps c, sl_ps b) { return sl_ps_make(sl_fp_adds(a.ps0, b.ps1), (float)c.ps1); }

static inline sl_ps sl_ps_sum1(sl_ps a, sl_ps c, sl_ps b) { return sl_ps_make((float)c.ps0, sl_fp_adds(a.ps0, b.ps1)); }

/* ps_res and ps_rsqrte: the hardware's estimates in each lane; ps_rsqrte's rounded to single. */
static inline sl_ps sl_ps_res(sl_ps b) { return sl_ps_make(sl_fp_fres(b.ps0), sl_fp_fres(b.ps1)); }

static inline sl_ps sl_ps_rsqrte(sl_ps b) {
    return sl_ps_make((float)sl_fp_frsqrte(b.ps0), (float)sl_fp_frsqrte(b.ps1));
}

/* divw and divwu, and the remainders that the console's compilers build from them (divw, mullw, subf), with Gekko's
   results where C's are undefined and x86's divide traps: a zero divisor, and INT32_MIN / -1. There divwu gives 0,
   divw gives -1 for a negative dividend and 0 for any other, and a remainder is the dividend less that times the
   divisor. A port's portability edit puts one of these where game code relies on such a division. */
static inline uint32_t sl_int_divwu(uint32_t a, uint32_t b) { return b == 0 ? 0 : a / b; }

static inline int32_t sl_int_divw(int32_t a, int32_t b) {
    if (b == 0 || (a == INT32_MIN && b == -1))
        return a < 0 ? -1 : 0;
    return a / b;
}

static inline uint32_t sl_int_remwu(uint32_t a, uint32_t b) { return a - sl_int_divwu(a, b) * b; }

static inline int32_t sl_int_remw(int32_t a, int32_t b) {
    return (int32_t)((uint32_t)a - (uint32_t)sl_int_divw(a, b) * (uint32_t)b);
}

/* rotlw: x rotated left by n bits, n taken modulo 32. */
static inline uint32_t sl_int_rotlw(uint32_t x, int n) {
    const unsigned int s = (unsigned int)n & 31;
    return (x << s) | (x >> ((32 - s) & 31));
}

/* rlwinm: x rotated left by sh and masked to bits mb to me, numbered as the assembly numbers them, bit 0 the most
   significant. Where mb > me the mask wraps around, from mb to bit 31 and from bit 0 to me. The simplified forms are
   rlwinm with these operands: slwi x, n is (n, 0, 31 - n), srwi x, n is (32 - n, n, 31), clrlwi x, n is (0, n, 31),
   clrrwi x, n is (0, 0, 31 - n), and clrlslwi x, b, n is (n, b - n, 31 - n). */
static inline uint32_t sl_int_rlwinm(uint32_t x, int sh, int mb, int me) {
    const uint32_t from_mb = 0xffffffffu >> ((unsigned int)mb & 31);
    const uint32_t to_me = 0xffffffffu << (31 - ((unsigned int)me & 31));
    const uint32_t mask = (mb & 31) <= (me & 31) ? from_mb & to_me : from_mb | to_me;
    return sl_int_rotlw(x, sh) & mask;
}

SL_EXTERN_C_END

#endif
