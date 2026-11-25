// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: emu64/material.h must be valid C, because emu64's C glue calls it. Sets a combine mode, colors,
   G_TEXTURE, the adjust mode and a look-at, and asks for a fill rectangle's material with the render module
   stopped. */
#include <sonar/kit/emu64/material.h>

int sl_test_emu64_material_c(void);

int sl_test_emu64_material_c(void) {
    static const int8_t look_at[3] = {0, 127, 0};
    sl_emu64_textures* textures = sl_emu64_textures_create();
    sl_emu64_materials* materials = sl_emu64_materials_create(textures);
    if (!materials) {
        sl_emu64_textures_destroy(textures);
        return 1;
    }
    sl_emu64_projection projection = {
        {{1.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 1.0f}},
        1.0f,
        100.0f,
        0};
    sl_emu64_set_combine(materials, SL_EMU64_G_SETCOMBINE << 24, 0);
    sl_emu64_set_prim_color(materials, 0x11223344u, 0x80);
    sl_emu64_set_fill_color(materials, 0x07C10000u);
    sl_emu64_set_projection(materials, &projection);
    sl_emu64_set_texture(materials, 0xD7000002u, 0xFFFFFFFFu);
    sl_emu64_set_texture_adjust(materials, 1);
    sl_emu64_set_look_at(materials, 0, look_at);
    sl_emu64_draw_material out;
    int failed = sl_emu64_material(materials, SL_EMU64_DRAW_FILL_RECTANGLE, 0, &out) != 1;
    failed = failed || out.material.id != 0 || out.params.registers[1][1] != 0xF8 || out.params.registers[1][3] != 0x80;
    failed = failed || out.texture_matrices != 0 || out.texture_mtx[1].m[2][2] != 1.0f;
    sl_emu64_materials_frame(materials);
    sl_emu64_materials_reset(materials);
    sl_emu64_materials_destroy(materials);
    sl_emu64_textures_destroy(textures);
    return failed;
}
