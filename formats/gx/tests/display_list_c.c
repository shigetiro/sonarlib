// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: display_list.h must be valid C, because C kits decode the display lists games build. Decodes
   one direct triangle through the C API, and describes a result. */
#include <sonar/fmt/gx/display_list.h>

#include <string.h>

int sl_test_gx_display_list_c(void);

static int count_draws(void* user, const sl_gx_draw* draw) {
    *(uint32_t*)user += draw->vertex_count;
    return 0;
}

int sl_test_gx_display_list_c(void) {
    /* Positions direct, XY u8, in vertex format 0. */
    const unsigned char list[] = {0x08, 0x50, 0x00, 0x00, 0x02, 0x00, 0x90, 0x00, 0x03, 1, 2, 3, 4, 5, 6};
    sl_gx_vertex_state state = {0};
    sl_gx_dl_callbacks callbacks = {SL_SIZE(sl_gx_dl_callbacks)};
    uint32_t vertices = 0;
    callbacks.user = &vertices;
    callbacks.draw = count_draws;
    sl_gx_vertex scratch[3];
    if (sl_gx_dl_decode(list, sizeof list, &state, &callbacks, scratch, 3, NULL) != SL_GX_DL_OK)
        return 1;
    if (vertices != 3 || scratch[2].position[1] != 6.0f)
        return 2;
    uint32_t indices[6];
    if (sl_gx_triangulate(SL_GX_QUADS, 4, 0, indices, 6) != 6 || indices[4] != 2)
        return 3;
    /* A value past the enum's, which C++ cannot form: the enum is an int here. */
    if (strcmp(sl_gx_dl_result_string((sl_gx_dl_result)(SL_GX_DL_INVALID_ARGUMENT + 1)), "unknown result") != 0)
        return 4;
    return 0;
}
