// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: gx_frontend.h must be valid C, because C ports record GX streams through it. Creates a front
   end, gives and sets its state, records nothing into no frame, and reads the native registers of an empty state, a
   texture coordinate of nothing and the sampler of no texture map. */
#include <sonar/dev/gx_frontend.h>

int sl_test_gx_frontend_c(void);

int sl_test_gx_frontend_c(void) {
    sl_gxf_desc desc = {0};
    sl_gxf* gxf = sl_gxf_create(&desc);
    if (!gxf)
        return 1;
    sl_gxf_get_state(gxf, NULL, NULL, NULL);
    sl_gxf_set_state(gxf, NULL, NULL, NULL);
    if (sl_gxf_commands(gxf, NULL, 0, NULL) != SL_GX_DL_OK || sl_gxf_record(gxf, NULL) != SL_ERROR_INVALID_ARGUMENT ||
        sl_gxf_record_more(gxf, NULL) != SL_ERROR_INVALID_ARGUMENT)
        return 2;
    const sl_gxf_vertex* vertices = NULL;
    if (sl_gxf_recorded_vertices(gxf, &vertices) != 0)
        return 3;
    sl_gxf_destroy(gxf);
    sl_gx_register_state registers;
    sl_gx_register_state_init(&registers);
    if (sl_gxf_scissor(&registers).width != 1 || sl_gxf_viewport(&registers).width != 0.0f)
        return 4;
    sl_material_desc material;
    if (sl_gxf_material(NULL, SL_GX_TRIANGLES, &material, NULL) != 0)
        return 5;
    float uv[2] = {1.0f, 1.0f};
    sl_gxf_texcoord(NULL, NULL, NULL, NULL, 0, uv);
    if (uv[0] != 0.0f || uv[1] != 0.0f)
        return 6;
    uint8_t color[4] = {1, 1, 1, 1};
    sl_gxf_channel_color(NULL, NULL, NULL, NULL, 0, color);
    if (color[0] != 0 || color[3] != 0)
        return 7;
    sl_sampler_desc sampler;
    sampler.lod_bias = 1.0f;
    sl_gxf_sampler(NULL, &sampler);
    if (sampler.lod_bias != 0.0f || sampler.wrap_u != SL_WRAP_REPEAT)
        return 8;
    return 0;
}
