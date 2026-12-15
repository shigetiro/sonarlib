// SPDX-License-Identifier: GPL-3.0-or-later
// A GX texture's names in Dolphin's texture packs, as Dolphin's TextureInfo::CalculateTextureName computes them and its
// HiresTextures.cpp looks them up. The texture cache's, kept apart for their tests. Any thread.
#pragma once

#include <sonar/fmt/gx/texture.h>

#include <cstdint>

namespace sonar::gx {

struct PackNames {
    // The names, in the order Dolphin looks them up: the texture's own, then its texels' with any palette, then its
    // palette's with any texels.
    static constexpr uint32_t count = 3;
    char names[count][96];
    const char* list[count];
};

// The names of the texture whose first level is first, `_m` added for levels: Dolphin's
// `tex1_<width>x<height>[_m]_<texels>[_<palette>]_<format>`, its hashes XXH64 with seed 0 as 16 lowercase hex digits,
// the texels' over the level's sl_gx_texture_size() bytes, padding texels included, and a CI format's palette's over
// its big-endian entries from the smallest index the texels hold to the largest. False, with no names, for a level
// whose bytes are fewer than that, or a CI format's whose largest index is past its palette's entries.
bool pack_names(const sl_gx_texture& first, bool levels, PackNames* out);

} // namespace sonar::gx
