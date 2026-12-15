// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: material.h must be valid C, because C tools decode register state. Decodes the starting state
   through the C API. */
#include <sonar/fmt/gx/material.h>

int sl_test_gx_material_c(void);

int sl_test_gx_material_c(void) {
    sl_gx_register_state state;
    sl_gx_register_state_init(&state);
    sl_gx_register_bp_write(&state, 0x00000400u); /* two stages */
    sl_gx_material material;
    sl_gx_material_decode(&state, &material);
    if (material.stage_count != 2 || material.stages[1].texmap != SL_GX_TEXMAP_NULL)
        return 1;
    sl_gx_material_params params;
    sl_gx_material_params_decode(&state, &params);
    if (params.konst[3][3] != 0 || params.ambient[1][3] != 0)
        return 2;
    if (material.xf_channel_count != 0 || material.channels[3].attenuation != 0)
        return 3;
    return 0;
}
