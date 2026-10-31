/* Compiled as C11: material.h must be valid C, because C tools decode register state. Decodes the starting state
   through the C API. */
#include <sonar/gx/material.h>

int sl_test_gx_material_c(void);

int sl_test_gx_material_c(void) {
    sl_gx_register_state state;
    sl_gx_register_state_init(&state);
    sl_gx_register_bp_write(&state, 0x00000400u); /* two stages */
    sl_gx_material material;
    sl_gx_material_decode(&state, &material);
    if (material.stage_count != 2 || material.stages[1].texmap != SL_GX_TEXMAP_NULL)
        return 1;
    sl_gx_material_colors colors;
    sl_gx_material_colors_decode(&state, &colors);
    if (colors.konst[3][3] != 0)
        return 2;
    return 0;
}
