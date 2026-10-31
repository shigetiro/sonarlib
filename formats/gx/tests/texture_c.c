/* Compiled as C11: texture.h must be valid C, because C game code decodes textures it builds at runtime. Decodes
   one I8 tile through the C API. */
#include <sonar/gx/texture.h>

int sl_test_gx_texture_c(void);

int sl_test_gx_texture_c(void) {
    unsigned char tile[32];
    for (int i = 0; i < 32; ++i)
        tile[i] = (unsigned char)i;
    sl_gx_texture texture = {0};
    texture.format = SL_GX_TF_I8;
    texture.width = 8;
    texture.height = 4;
    texture.data = tile;
    texture.size = sizeof tile;
    unsigned char out[32] = {0};
    if (sl_gx_native_target(SL_GX_TF_I8) != SL_GX_TARGET_R8)
        return 1;
    if (sl_gx_texture_decode(&texture, SL_GX_TARGET_R8, out, sizeof out) != 32)
        return 2;
    if (out[9] != 9)
        return 3;
    return 0;
}
