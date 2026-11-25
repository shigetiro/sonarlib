// SPDX-License-Identifier: GPL-3.0-or-later
// emu64's materials (material.h), as the kit's tests and its draw path read them.
#pragma once

#include <sonar/kit/emu64/material.h>
#include <sonar/kit/emu64/texture.h>

#include <cstdint>

namespace sonar::emu64 {

// The description of the material the last sl_emu64_material call gave, or would have, its combiner the kit's copy;
// valid until the next call.
const sl_material_desc& last_description(const sl_emu64_materials& materials);

// The materials' texture state, as draw_rectangle and the draw path read it.
struct TextureState {
    bool on;                     // G_TEXTURE's on
    uint8_t tile, level;         // G_TEXTURE's tile and level
    float scale_s, scale_t;      // texture_scale_s and texture_scale_t
    uint8_t adjust;              // texture_adjust_mode: G_TA_N64 (0) or G_TA_DOLPHIN (1)
    int8_t look_at[2][3];        // lookAt: x, then y
    uint32_t othermode_high;     // othermode high
    sl_emu64_textures* textures; // the textures the materials set up
};

TextureState texture_state(const sl_emu64_materials& materials);

} // namespace sonar::emu64
