// SPDX-License-Identifier: GPL-3.0-or-later
// Texture conversions for GPUs that lack a format: the GPU sink turns RGB565 and BC1 textures into RGBA8 at creation
// when the device cannot sample them as they are. A pack's BC1, BC2 and BC3 replacements are decoded to make their
// levels (texture_levels.hpp).
#pragma once

#include <cstdint>

namespace sonar::render {

// One level of width x height RGB565 texels, little-endian with red in the top 5 bits, into RGBA8 with alpha 255.
// Each channel widens by repeating its top bits, so 0 stays 0 and the largest value becomes 255.
void rgb565_to_rgba8(const uint8_t* in, uint32_t width, uint32_t height, uint8_t* out);

// One level of width x height RGBA4444 texels (R4 G4 B4 A4 from top to bottom, little-endian) into RGBA8.
void rgba4444_to_rgba8(const uint8_t* in, uint32_t width, uint32_t height, uint8_t* out);

// One level of width x height RGB5A1 texels (R5 G5 B5 A1 from top to bottom, little-endian) into RGBA8.
void rgb5a1_to_rgba8(const uint8_t* in, uint32_t width, uint32_t height, uint8_t* out);

// One level of width x height BC1 texels into RGBA8. The input is the level's whole 4 x 4 blocks, row by row; the
// texels of edge blocks past the level's sides are dropped. Each block holds two RGB565 endpoints, then 2 bits per
// texel, row by row, the first texel in the lowest bits. When the first endpoint is larger, the other two colors
// lie a third and two thirds of the way to the second; otherwise the third color is halfway and the fourth is
// transparent black.
void bc1_to_rgba8(const uint8_t* in, uint32_t width, uint32_t height, uint8_t* out);

// One level of BC2 texels into RGBA8, its blocks as BC1's: 4 bits of alpha a texel, row by row, the first texel in
// the lowest bits, widened by 17, then a BC1 color block always of four colors.
void bc2_to_rgba8(const uint8_t* in, uint32_t width, uint32_t height, uint8_t* out);

// One level of BC3 texels into RGBA8, its blocks as BC1's: two alpha endpoints, then 3 bits a texel, row by row, the
// first texel in the lowest bits, then a BC1 color block always of four colors. When the first endpoint is larger,
// the six other alphas lie a seventh apart from it to the second; otherwise the first four lie a fifth apart, the
// fifth is 0 and the sixth 255. Each mix is rounded to nearest.
void bc3_to_rgba8(const uint8_t* in, uint32_t width, uint32_t height, uint8_t* out);

// The 16 alphas of one block, row by row, as bc1_to_rgba8, bc2_to_rgba8 and bc3_to_rgba8 decode them, for a reader of
// alpha alone (ray_cutouts.hpp): a BC1 block of 8 bytes, a BC2 or BC3 block of 16.
void bc1_alphas(const uint8_t* block, uint8_t* alphas);
void bc2_alphas(const uint8_t* block, uint8_t* alphas);
void bc3_alphas(const uint8_t* block, uint8_t* alphas);

} // namespace sonar::render
