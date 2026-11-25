// SPDX-License-Identifier: GPL-3.0-or-later
// emu64's combiner (material.h): the TEV stages emu64's combine sets GX's to for each N64 combine mode, kept in a
// combiner description that stands for GX's TEV state. As with GX's state, a call sets only the stages emu64 sets,
// and the others keep what earlier calls left.
//
// The mapping is emu64's, with its debug flags (aflags) clear, as the game leaves them. A G_SETCOMBINE_TEV command,
// the form emu64 rewrites a static display list's G_SETCOMBINE into the first time it runs, gives its stages as it
// holds them (combine_tev). Any other command is one of the 33 modes emu64 maps by hand (combine_manual), or else
// goes through its general mapping (combine_auto), which makes no stages for a mode that reads TEXEL1; emu64
// reports such a mode as unsupported and draws one stage of white with KONST alpha.
//
// The stages read emu64's registers and konst values: REG0 is the fill color with the primitive color's LOD fraction
// as its alpha, REG1 the primitive color and REG2 the environment color. KONST alpha is 255, and every stage's
// texture and coordinates are emu64's tile 0 or 1, as textures and coordinates 0 and 1.
#pragma once

#include <sonar/kit/emu64/material.h>

#include <cstdint>

namespace sonar::emu64 {

struct CombineResult {
    uint8_t path;         // sl_emu64_combine_path
    uint8_t texgen_count; // the coordinate generators emu64 turns on with the stages (GXSetNumTexGens): 1 or 2
};

// Sets desc's stages, stage count and swap tables as GX's are when emu64_init has run: GXInit's state, then
// emu64's. The rest of desc is the caller's.
void combiner_init(sl_combiner_desc* desc);

// Sets desc's stages as emu64's combine sets GX's for the combine mode it holds: the command's two words, w0 the
// one with the command byte, and othermode high's cycle type, G_CYC_1CYCLE to G_CYC_FILL (0 to 3). Like emu64, it
// takes the second cycle when the cycle type's low bit is set, as for G_CYC_2CYCLE and G_CYC_FILL. A command byte
// other than G_SETCOMBINE_TEV reads as G_SETCOMBINE, as emu64 keeps a G_SETCOMBINE_NOTEV. The stages emu64 does not
// set keep what desc had. With a null desc, only the result is given.
CombineResult combine(sl_combiner_desc* desc, uint32_t w0, uint32_t w1, uint32_t cycle_type);

// emu64's replace_combine_to_tev, which dl_G_SETCOMBINE runs on a G_SETCOMBINE command after taking its mode: true
// with the G_SETCOMBINE_TEV words it writes over the command, or false where it writes G_SETCOMBINE_NOTEV's command
// byte instead, for a mode that reads TEXEL1 in either cycle or a cycle whose color or alpha b input is neither zero
// nor its d input. Both cycles are tested whatever the cycle type. w0's command byte is not read.
bool combine_to_tev(uint32_t w0, uint32_t w1, uint32_t& tev_w0, uint32_t& tev_w1);

} // namespace sonar::emu64
