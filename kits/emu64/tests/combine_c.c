/* Compiled as C11: emu64/combine.h must be valid C. */
#include <sonar/emu64/combine.h>

int sl_test_emu64_combine_c(void);

int sl_test_emu64_combine_c(void) {
    sl_combiner_desc desc;
    sl_emu64_combine_result result;
    sl_emu64_combiner_init(&desc);
    if (desc.stage_count != 2 || desc.swap[3][0] != 2)
        return 1;
    /* G_SETCOMBINE_TEV, one cycle: the texture's color times the rasterized color */
    result = sl_emu64_combine(&desc, 0xD0F2FE17u, 0xF8AFF04Fu, 0);
    if (result.path != SL_EMU64_COMBINE_TEV || result.texgen_count != 1)
        return 2;
    return desc.stages[0].color.b == SL_CC_TEXC && desc.stages[0].color.c == SL_CC_RASC ? 0 : 3;
}
