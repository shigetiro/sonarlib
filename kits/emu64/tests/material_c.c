/* Compiled as C11: emu64/material.h must be valid C, because emu64's C glue calls it. Sets a combine mode and colors
   and asks for a fill rectangle's material with the render module stopped. */
#include <sonar/emu64/material.h>

int sl_test_emu64_material_c(void);

int sl_test_emu64_material_c(void) {
    sl_emu64_materials* materials = sl_emu64_materials_create();
    if (!materials)
        return 1;
    sl_emu64_projection projection = {
        {{1.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 1.0f}},
        1.0f,
        100.0f,
        0};
    sl_emu64_set_combine(materials, SL_EMU64_G_SETCOMBINE << 24, 0);
    sl_emu64_set_prim_color(materials, 0x11223344u, 0x80);
    sl_emu64_set_fill_color(materials, 0x07C10000u);
    sl_emu64_set_projection(materials, &projection);
    sl_emu64_draw_material out;
    int failed = sl_emu64_material(materials, SL_EMU64_DRAW_FILL_RECTANGLE, 0, &out) != 1;
    failed = failed || out.material.id != 0 || out.params.registers[1][1] != 0xF8 || out.params.registers[1][3] != 0x80;
    sl_emu64_materials_frame(materials);
    sl_emu64_materials_reset(materials);
    sl_emu64_materials_destroy(materials);
    return failed;
}
