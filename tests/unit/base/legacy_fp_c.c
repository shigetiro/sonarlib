/* Compiled as C11: legacy_fp.h must be valid C. */
#include <sonar/legacy_fp.h>

int sl_test_legacy_fp_c(void);

int sl_test_legacy_fp_c(void) {
    if (sl_fp_fabs(-1.5) != 1.5)
        return 1;
    if (sl_fp_frsqrte(1.0) >= 1.0 || sl_fp_frsqrte(1.0) < 0.999)
        return 2;
    return sl_fp_fres(2.0) < 0.5 && sl_fp_fres(2.0) > 0.499 ? 0 : 3;
}
