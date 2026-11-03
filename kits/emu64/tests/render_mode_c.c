/* Compiled as C11: emu64/render_mode.h must be valid C. */
#include <sonar/emu64/render_mode.h>

int sl_test_emu64_render_mode_c(void);

int sl_test_emu64_render_mode_c(void) {
    sl_emu64_render_state state;
    sl_combiner_desc combiner;
    sl_emu64_render_init(&state, &combiner);
    if (state.material.cull != SL_CULL_FRONT || combiner.output != SL_COMBINER_OUTPUT_RGBA6_DITHER)
        return 1;
    /* RM_AA_ZB_XLU_SURF: less, without depth writes, blended by source alpha */
    sl_emu64_zmode(&state, 0x49D8u, 0);
    sl_emu64_blend_mode(&state, 0x49D8u, 0);
    if (state.material.depth_compare != SL_DEPTH_LESS || !(state.material.flags & SL_MATERIAL_NO_DEPTH_WRITE))
        return 2;
    if (state.material.blend != SL_BLEND_CUSTOM || state.material.blend_equation.color_src != SL_BLEND_FACTOR_SRC_ALPHA)
        return 3;
    /* G_CULL_FRONT | G_CULL_BACK */
    sl_emu64_cullmode(&state, 0x600u);
    if (state.cull_all != 1 || state.material.cull != SL_CULL_NONE)
        return 4;
    /* the blender's fog color and G_FOG, with no multiplier: no fog, GXSetFog's B of 0.5 */
    sl_combiner_params params;
    if (sl_emu64_fog(&combiner, &params, 0xC0000000u, 0x10000u, 0, 0, NULL, 0x11223344u) != 0)
        return 5;
    return combiner.fog == SL_FOG_NONE && params.fog_b_magnitude == 4194319u && params.fog_b_shift == 1 &&
                   params.fog_color[0] == 0x11
               ? 0
               : 6;
}
