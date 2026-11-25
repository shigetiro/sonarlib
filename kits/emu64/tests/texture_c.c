// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: emu64/texture.h must be valid C, because emu64's C glue calls it. Sets a CI4 tile and binds it
   with the render module stopped, then takes a G_SETTIMG, refuses another command and resets the textures. */
#include <sonar/kit/emu64/texture.h>

int sl_test_emu64_texture_c(void);

int sl_test_emu64_texture_c(void) {
    static const unsigned char texels[32] = {0x01};
    static const uint16_t palette[16] = {0x8001};
    sl_emu64_textures* textures = sl_emu64_textures_create();
    if (!textures)
        return 1;
    sl_emu64_tile tile = {0};
    tile.texels = texels;
    tile.width = 8;
    tile.height = 8;
    tile.format = SL_GX_TF_CI4;
    tile.wrap_t = SL_GX_REPEAT;
    tile.nearest = 1;
    sl_texture_binding binding;
    int failed = sl_emu64_load_palette(textures, 0, palette, 16) != 1 || sl_emu64_set_tile(textures, 0, &tile) != 1 ||
                 sl_emu64_bind_tile(textures, 0, &binding) != 0;
    failed = failed || binding.texture.id != 0 || binding.sampler.wrap_v != SL_WRAP_REPEAT ||
             binding.sampler.mag_filter != SL_FILTER_NEAREST;
    failed = failed || sl_emu64_tile_command(textures, 0xFD100000u, 0, texels) != 1 ||
             sl_emu64_tile_command(textures, 0xE7000000u, 0, 0) != 0;
    sl_emu64_textures_reset(textures);
    sl_emu64_textures_frame(textures);
    sl_emu64_textures_destroy(textures);
    return failed;
}
