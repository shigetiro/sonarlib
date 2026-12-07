// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: sonar/legacy/fp.h and sonar/legacy/math.h must be valid C. */
#include <sonar/legacy/fp.h>
#include <sonar/legacy/math.h>

int sl_test_legacy_fp_c(void);

int sl_test_legacy_fp_c(void) {
    if (sl_fp_fabs(-1.5) != 1.5)
        return 1;
    if (sl_fp_frsqrte(1.0) >= 1.0 || sl_fp_frsqrte(1.0) < 0.999)
        return 2;
    if (!(sl_fp_fres(2.0) < 0.5 && sl_fp_fres(2.0) > 0.499))
        return 3;
    const float pair[2] = {2.0f, 3.0f};
    const sl_ps r = sl_ps_madds1(sl_ps_load(pair), sl_ps_load(pair), sl_ps_fill(1.0));
    if (sl_int_divwu(1u, 0u) != 0u || sl_int_divw(-1, 0) != -1)
        return 5;
    if (sl_ps_quantize(sl_ps_dequantize(-7, 1), 1, -128, 127) != -7)
        return 6;
    /* The instructions that move between floats and integers, and the double fused forms. */
    int32_t word = 0;
    sl_fp_stfiwx(&word, sl_fp_fctiw(-2.5));
    if (word != -2)
        return 7;
    sl_fp_stfiwx(&word, sl_fp_fctiwz(2147483648.0));
    if (word != INT32_MAX)
        return 8;
    if (sl_fp_fctiw_i32(-2.5) != -2 || sl_fp_fctiw_i32(2147483647.5) != INT32_MAX ||
        sl_fp_fctiw_i32(-2147483647.5) != INT32_MIN)
        return 8;
    if (sl_fp_fctiwz_i32(-1e10) != INT32_MIN || (uint8_t)sl_fp_fctiwz_i32(-1.34) != 0xffu)
        return 8;
    if (sl_fp_adds_f(1.5f, 2.25f) != 3.75f || sl_fp_subs_f(5.0f, 1.5f) != 3.5f || sl_fp_muls_f(2.0f, 3.5f) != 7.0f ||
        sl_fp_divs_f(7.0f, 2.0f) != 3.5f || sl_fp_madds_f(2.0f, 3.0f, 1.0f) != 7.0f ||
        sl_fp_msubs_f(2.0f, 3.0f, 1.0f) != 5.0f || sl_fp_nmadds_f(2.0f, 3.0f, 1.0f) != -7.0f ||
        sl_fp_nmsubs_f(2.0f, 3.0f, 1.0f) != -5.0f)
        return 13;
    if (sl_fp_from_words(0x43300000u, 0x80000000u) != 4503601774854144.0)
        return 9;
    if (sl_fp_madd(2.0, 3.0, 1.0) != 7.0 || sl_fp_msub(2.0, 3.0, 1.0) != 5.0 || sl_fp_nmadd(2.0, 3.0, 1.0) != -7.0 ||
        sl_fp_nmsub(2.0, 3.0, 1.0) != -5.0)
        return 10;
    /* psq_l and psq_st with a GQR of s16 scaled by 8, and the address d(r). */
    int16_t s16s[3] = {256, -512, 0};
    const char* r3 = (const char*)s16s;
    const sl_ps q = sl_ps_psq_l(SL_PS_EA(r3, 0), 0, 0x08070807u);
    sl_ps_psq_st(SL_PS_EA(r3, 4), q, 1, 0x08070807u);
    if (q.ps0 != 1.0 || q.ps1 != -2.0 || s16s[2] != 256)
        return 11;
    if (sl_int_rotlw(0x80000001u, 1) != 3u || sl_int_rlwinm(0x12345678u, 8, 28, 3) != 0x30000002u)
        return 12;
    return r.ps0 == 7.0 && r.ps1 == 10.0 ? 0 : 4;
}
