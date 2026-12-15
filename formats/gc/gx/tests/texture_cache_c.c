// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: texture_cache.h must be valid C, because C game code and kits make native textures through it.
   Maps GX's sampling and asks for a texture with the render module stopped, by each call, made ahead or not. */
#include <sonar/fmt/gx/texture_cache.h>

int sl_test_gx_texture_cache_c(void);

int sl_test_gx_texture_cache_c(void) {
    sl_gx_texmap map = {0};
    map.wrap_s = SL_GX_MIRROR;
    map.min_filter = SL_GX_NEAR_MIP_LIN;
    map.mag_filter = SL_GX_LINEAR;
    sl_sampler_desc sampler;
    sl_gx_sampler(&map, &sampler);
    if (sampler.wrap_u != SL_WRAP_MIRROR || sampler.wrap_v != SL_WRAP_CLAMP ||
        sampler.min_filter != SL_FILTER_NEAREST || sampler.mip_filter != SL_FILTER_LINEAR ||
        sampler.mag_filter != SL_FILTER_LINEAR)
        return 1;
    static const unsigned char texels[32] = {0x88};
    sl_gx_texture level = {0};
    level.format = SL_GX_TF_I8;
    level.width = 8;
    level.height = 4;
    level.data = texels;
    level.size = sizeof texels;
    sl_gx_texture_cache* cache = sl_gx_texture_cache_create();
    int failed = !cache || sl_gx_texture_cache_get(cache, &level, 1).id != 0 ||
                 sl_gx_texture_cache_get_hashed(cache, &level, 0).id != 0 ||
                 sl_gx_texture_cache_prepare(cache, &level, 1).id != 0 ||
                 sl_gx_texture_cache_prepare_hashed(cache, &level, 0).id != 0;
    sl_gx_texture_cache_texels_changed(cache, texels, sizeof texels);
    sl_gx_texture_cache_frame(cache);
    sl_gx_texture_cache_destroy(cache);
    return failed ? 2 : 0;
}
