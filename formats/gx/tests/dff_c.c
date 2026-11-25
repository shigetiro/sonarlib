// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: dff.h must be valid C, because C tools read FIFO logs. Refuses a buffer that is not a log
   through the C API, reads its registers as empty, and sizes main memory. */
#include <sonar/dev/gx_dff.h>

int sl_test_gx_dff_c(void);

int sl_test_gx_dff_c(void) {
    static const unsigned char not_a_log[128];
    sl_gx_dff dff;
    if (sl_gx_dff_open(not_a_log, sizeof not_a_log, &dff) != SL_GX_DFF_NOT_A_LOG)
        return 1;
    sl_gx_vertex_state state;
    sl_gx_dff_vertex_state(&dff, &state);
    if (state.vcd_lo != 0 || sl_gx_dff_register(&dff, SL_GX_DFF_CP, 0x50) != 0)
        return 2;
    sl_gx_register_state registers;
    sl_gx_dff_register_state(&dff, &registers);
    if (registers.bp[0xFE] != 0xFFFFFFu || registers.xf[0] != 0)
        return 3;
    if (sl_gx_dff_memory_size(3) != 4 || sl_gx_dff_memory_read(NULL, 0, 0) != NULL)
        return 4;
    return 0;
}
