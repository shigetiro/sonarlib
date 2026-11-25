// SPDX-License-Identifier: GPL-3.0-or-later
// emu64's render state (material.h): the GX state emu64 sets outside the combiner, from the render mode in othermode
// low and the geometry mode, in its zmode, blend_mode, alpha_compare and cullmode, and with its fog factors and
// projection, GX's fog, in dirty_check. It is kept in a material description, in the combiner description
// combine.hpp fills and in a draw's combiner parameters, which together stand for GX's state. As with GX's state, a
// call sets only what emu64's sets, and the rest keeps what earlier calls left: zmode sets the color and alpha
// writes only for a decal that tests depth.
//
// The mapping is emu64's, with its debug flags (aflags) clear, as the game leaves them, onto an RGBA6 EFB, whose
// alpha GX writes and blends as Dolphin does. GX's state becomes core's as the GX front end maps it
// (sl_gxf_material): blending by SL_BLEND_CUSTOM equations whose alpha takes the color's factors, and culling with
// front and back swapped, since GX's front faces wind clockwise on screen and core's counter-clockwise. State that
// draws the same is described the same: a depth test that always passes is SL_MATERIAL_NO_DEPTH_TEST with
// SL_DEPTH_LEQUAL, an alpha test that keeps every alpha is off with its fields 0, a comparison of one that always
// passes is ALWAYS against 0, and an equation the blend ignores is 0.
#pragma once

#include <sonar/kit/emu64/material.h>

#include <cstdint>

namespace sonar::emu64 {

// The GX state emu64 sets outside the combiner.
struct RenderState {
    // blend, blend_equation, cull, depth_compare, and SL_MATERIAL_NO_DEPTH_TEST, NO_DEPTH_WRITE, NO_COLOR_WRITE and
    // NO_ALPHA_WRITE in flags; the rest is the caller's
    sl_material_desc material;
    // 1: GX_CULL_ALL, under which triangles draw nothing; material.cull is then SL_CULL_NONE, for lines and points
    uint8_t cull_all;
};

// Sets state, and combiner's alpha test, early depth test, fog, output, destination alpha, write and depth texture,
// as GX's are when emu64_init has run: GXInit's state, then emu64's. The combiner's stages are combiner_init's
// (combine.hpp). Either may be null.
void render_init(RenderState* state, sl_combiner_desc* combiner);

// Sets state's depth test and write, and for a decal that tests depth its color and alpha writes, as emu64's zmode
// sets GX's for othermode low and the geometry mode.
void zmode(RenderState* state, uint32_t othermode_low, uint32_t geometry_mode);

// Sets state's blend and blend equation as emu64's blend_mode sets GX's.
void blend_mode(RenderState* state, uint32_t othermode_low, uint32_t geometry_mode);

// Sets combiner's alpha test and early depth test as emu64's alpha_compare sets GX's, for othermode low, the blend
// color's alpha and emu64's texture edge alpha. emu64 tests depth early only when its alpha test keeps every alpha,
// where the order changes nothing, so early_depth is 0.
void alpha_compare(sl_combiner_desc* combiner, uint32_t othermode_low, uint8_t blend_alpha, uint8_t tex_edge_alpha);

// Sets state's culling as emu64's cullmode sets GX's for the geometry mode: G_CULL_FRONT is GX_CULL_BACK, core's
// SL_CULL_FRONT, G_CULL_BACK GX_CULL_FRONT, core's SL_CULL_BACK, and both GX_CULL_ALL.
void cullmode(RenderState* state, uint32_t geometry_mode);

// Sets combiner's fog, and params' fog_a, fog_c, fog_b_magnitude, fog_b_shift and fog_color, as emu64's dirty_check
// sets GX's fog when it is dirtied: linear fog between the depths the projection gives the N64 fog factors,
// G_MW_FOG's multiplier and offset, when the first cycle of othermode low's blender takes the fog color, the geometry
// mode has G_FOG and the multiplier is not 0, and no fog otherwise. color is G_SETFOGCOLOR's, 0xRRGGBBAA. The values
// are those GXSetFog's registers decode to (formats/gx), computed as the console computes them, to their bits on
// every host, a NaN's included; core skips a draw whose fog_a or fog_c is not finite. Returns 1 for fog, after which
// emu64 clears the dirty flag, and 0 for none, after which it leaves the flag set and sets the same again at the
// next check. projection is read only for fog; combiner or params may be null.
int fog(sl_combiner_desc* combiner, sl_combiner_params* params, uint32_t othermode_low, uint32_t geometry_mode,
        int16_t zmult, int16_t zoffset, const sl_emu64_projection* projection, uint32_t color);

} // namespace sonar::emu64
