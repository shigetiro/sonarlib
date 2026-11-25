// SPDX-License-Identifier: GPL-3.0-or-later
// DDS files as Dolphin's texture packs hold them, read from their bytes by Dolphin's rules (its CustomTextureData.cpp,
// ParseDDSHeader and LoadDDSTexture): a 2D texture in BC1 (DXT1 or DXGI 71), BC2 (DXT3 or 74), BC3 (DXT5 or 77) or BC7
// (DXGI 98), or in A8R8G8B8, X8R8G8B8, X8B8G8R8, R8G8B8 or A8B8G8R8, which become RGBA8. A header with both its pitch
// and its linear-size flags gives each row of the first level a pitch, and the rows are packed tightly. Any thread.
#pragma once

#include <sonar/base/vector.hpp>
#include <sonar/render.h>

#include <cstddef>
#include <cstdint>

namespace sonar::render {

struct DdsLevels {
    sl_texture_format format = SL_TEXTURE_RGBA8;
    uint32_t width = 0, height = 0; // the first level's
    // Levels kept: each half the one before, each side at least 1, down to the first 1 x 1. The file's levels past
    // that, which Dolphin reads and then drops, count in read alone.
    uint32_t count = 0;
    uint32_t read = 0;     // levels the file holds as its header counts them, those past its end not counted
    Vector<uint8_t> bytes; // the kept levels, the largest first, tightly packed as sl_texture_desc.data
};

// Reads a DDS file's levels into *out: as many as its header counts, or with first_only, for a `_mip<N>` file, the
// first alone, of any sides. A level after the first that the file is too short for ends them. False, with *why
// saying why, for a file Dolphin refuses: no DDS magic, a short or 3D header, no width or height, an array or cube
// map, an unknown format, a block format's first level of sides not whole blocks without first_only, or a first
// level the file is too short for; and for a pitch shorter than a row, and memory running out.
bool read_dds(const uint8_t* data, size_t size, bool first_only, DdsLevels* out, const char** why);

} // namespace sonar::render
