// SPDX-License-Identifier: GPL-3.0-or-later
// Levels made for a texture of one level: a pack's replacement's, on the load's worker, by the rounded mean of the
// texels under each one, and BC7's decode and encode through basis_universal (third_party/basisu). Any thread.
#pragma once

#include <sonar/base/vector.hpp>
#include <sonar/render.h>

#include <cstdint>

namespace sonar::render {

// The level under one of width x height RGBA8 texels, each side halved and rounded down, to 1 at least: each texel
// the rounded mean of the four above it, (a + b + c + d + 2) / 4 in each channel. An odd side's last row or column
// is left out, as a level's sides are (texture_level_side), and a side of 1 is read twice.
void halve_rgba8(const uint8_t* in, uint32_t width, uint32_t height, uint8_t* out);

// One level of width x height BC7 texels into RGBA8, its 4 x 4 blocks row by row, the texels of edge blocks past the
// level's sides dropped: basis_universal's bc7u::unpack_bc7.
void bc7_to_rgba8(const uint8_t* in, uint32_t width, uint32_t height, uint8_t* out);

// One level of width x height RGBA8 texels into BC7 blocks, row by row, each edge block given the level's last row
// and column again past its sides: basis_universal's bc7f::fast_pack_bc7_auto_rgba with its default flags.
void rgba8_to_bc7(const uint8_t* in, uint32_t width, uint32_t height, uint8_t* out);

// Gives a texture of one level, in *bytes, every level down to 1 x 1, by the rounded mean (halve_rgba8), and sets
// *levels to their count. RGBA8 stays RGBA8; BC7 is decoded and its levels past the first encoded, its first level's
// bytes kept; BC1, BC2 and BC3 are decoded and the whole chain encoded as BC7, *format then BC7. False, *bytes as it
// was, for another format, a texture whose sides are both 1, or memory running out.
bool make_levels(sl_texture_format* format, uint32_t width, uint32_t height, Vector<uint8_t>* bytes, uint32_t* levels);

} // namespace sonar::render
