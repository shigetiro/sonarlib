/* emu64's combiner on classic materials (rendering.md, Classic materials). emu64, Animal Crossing's F3DEX2
   interpreter, turns each N64 combine mode it meets into TEV stages with GX calls; the kit makes the same stages in
   a combiner description, which the port's emu64 glue keeps as emu64's GX state and draws with. As with GX's
   state, a call sets only the stages emu64 sets, and the others keep what earlier calls left: the glue starts the
   description with sl_emu64_combiner_init where emu64_init starts GX's, once per frame, and passes the same one to
   each call after.

   The mapping is emu64's, with its debug flags (aflags) clear, as the game leaves them. A G_SETCOMBINE_TEV command,
   the form emu64 rewrites a static display list's G_SETCOMBINE into the first time it runs, gives its stages as it
   holds them (combine_tev). Any other command is one of the 33 modes emu64 maps by hand (combine_manual), or else
   goes through its general mapping (combine_auto), which makes no stages for a mode that reads TEXEL1; emu64
   reports such a mode as unsupported and draws one stage of white with KONST alpha.

   The stages read emu64's registers and konst values, which the glue gives the draw (sl_combiner_params): REG0 is
   the fill color with the primitive color's LOD fraction as its alpha, REG1 the primitive color and REG2 the
   environment color. KONST alpha is 255, and every stage's texture and coordinates are emu64's tile 0 or 1, as
   textures and coordinates 0 and 1. */
#ifndef SONAR_EMU64_COMBINE_H
#define SONAR_EMU64_COMBINE_H

#include <sonar/base/config.h>
#include <sonar/render.h>

#include <stdint.h>

SL_EXTERN_C_BEGIN

/* The command bytes of a combine mode: N64's, and the TEV form emu64 rewrites it to. */
#define SL_EMU64_G_SETCOMBINE 0xFCu
#define SL_EMU64_G_SETCOMBINE_TEV 0xD0u

/* Which of emu64's mappings made a combine mode's stages. */
typedef enum sl_emu64_combine_path {
    SL_EMU64_COMBINE_TEV = 0,        /* a G_SETCOMBINE_TEV command's own stages */
    SL_EMU64_COMBINE_MANUAL = 1,     /* one of the modes emu64 maps by hand */
    SL_EMU64_COMBINE_AUTO = 2,       /* the general mapping */
    SL_EMU64_COMBINE_UNSUPPORTED = 3 /* none: one stage of white and KONST alpha */
} sl_emu64_combine_path;

typedef struct sl_emu64_combine_result {
    uint8_t path;         /* sl_emu64_combine_path */
    uint8_t texgen_count; /* the coordinate generators emu64 turns on with the stages (GXSetNumTexGens): 1 or 2 */
} sl_emu64_combine_result;

/* Sets desc's stages, stage count and swap tables as GX's are when emu64_init has run: GXInit's state, then
   emu64's. The rest of desc is the caller's. */
SL_API void sl_emu64_combiner_init(sl_combiner_desc* desc);

/* Sets desc's stages as emu64's combine sets GX's for the combine mode it holds: the command's two words, w0 the
   one with the command byte, and othermode high's cycle type, G_CYC_1CYCLE to G_CYC_FILL (0 to 3). Like emu64, the
   kit takes the second cycle when the cycle type's low bit is set, as for G_CYC_2CYCLE and G_CYC_FILL. A command
   byte other than G_SETCOMBINE_TEV reads as G_SETCOMBINE, as emu64 keeps a G_SETCOMBINE_NOTEV. The stages emu64
   does not set keep what desc had. With a null desc, only the result is given. */
SL_API sl_emu64_combine_result sl_emu64_combine(sl_combiner_desc* desc, uint32_t w0, uint32_t w1, uint32_t cycle_type);

SL_EXTERN_C_END

#endif
