// SPDX-License-Identifier: GPL-3.0-or-later
// Load-time effect texture statistics and quantization-interval-constrained dequantization (Stage 3):
// - Computes per-texture luminance, saturation, alpha coverage, dark-alpha share, and edge sharpness once at load.
// - Expands low-bit-depth / 8-bit sprites to float, detects true per-channel quantization steps (including 4/5/6-bit
//   console formats unpacked to RGBA8), runs constrained smoothing clamped back into [q - 0.5*step, q + 0.5*step]
//   with exact zero preservation, and packs IEEE-754 binary16 RGBA16F levels for GPU upload.
#pragma once

#include <sonar/base/vector.hpp>
#include <sonar/render/resources.h>

#include <cstdint>

namespace sonar::render {

struct EffectTextureStats {
    uint8_t peak_luma = 0;  // 98th-percentile sRGB luminance of non-black texels (0..255)
    uint8_t mean_sat = 0;   // luminance-weighted HSV saturation (0..255)
    uint8_t alpha_cov = 0;  // fraction of texels with alpha > 4/255 (0..255)
    uint8_t dark_alpha = 0; // fraction of texels with alpha > 4/255 and luma < 8/255 (0..255)
    uint8_t edge_sharp = 0; // 95th-percentile normalized neighbor gradient magnitude (0..255)
    uint8_t crisp = 0;      // 1 when edge_sharp >= 89 (~0.35): Catmull-Rom; 0: 4-tap B-spline
    bool computed = false;
};

// Computes load-time effect texture statistics from raw level-0 texels. Returns false for unsupported formats (BC7) or
// empty/null inputs.
bool compute_effect_texture_stats(sl_texture_format format, uint32_t width, uint32_t height, const void* level0,
                                  EffectTextureStats& out);

// Expands level-0 texels to float, applies quantization-interval-constrained smoothing (6 Jacobi iterations clamped
// per channel to [q - 0.5*step, q + 0.5*step], locking exact zeros to 0), fills out_stats, and writes binary16
// RGBA16F texels (level 0 alone when mip_count <= 1, or full box-filtered mip chain when mip_count > 1) into out_half.
// Returns false for unsupported formats (BC7), invalid dimensions, or allocation failure.
bool reconstruct_effect_texture(sl_texture_format format, uint32_t width, uint32_t height, uint32_t mip_count,
                                const void* level0, Vector<uint16_t>& out_half, EffectTextureStats& out_stats);

// Converts a normalized [0, 1] float to IEEE-754 binary16.
uint16_t float_to_half(float v);

} // namespace sonar::render
