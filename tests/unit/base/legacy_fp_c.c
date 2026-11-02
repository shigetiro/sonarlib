/* Compiled as C11: legacy_fp.h and legacy_math.h must be valid C. */
#include <sonar/legacy_fp.h>
#include <sonar/legacy_math.h>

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
    return r.ps0 == 7.0 && r.ps1 == 10.0 ? 0 : 4;
}
