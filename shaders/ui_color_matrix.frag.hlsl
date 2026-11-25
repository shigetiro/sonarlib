// SPDX-License-Identifier: GPL-3.0-or-later
// The overlay's color matrix filters (brightness, contrast, invert, grayscale, sepia, hue-rotate, saturate), as RmlUi's
// GL3 renderer has them: the matrix times the layer's premultiplied color, its alpha kept, with fullscreen.vert.
// Fragment uniform buffer 0 holds the matrix; fragment texture 0 is the layer.
#include "fullscreen.hlsli"

cbuffer ColorMatrix : register(b0, space3) {
    // Stored row by row: element (row r, column c) is float r * 4 + c.
    row_major float4x4 color_matrix;
};

Texture2D<float4> layer_texture : register(t0, space2);
SamplerState layer_sampler : register(s0, space2);

float4 main(FullscreenVertex v) : SV_Target0 {
    const float4 color = layer_texture.SampleLevel(layer_sampler, v.uv, 0.0);
    return float4(mul(color_matrix, color).rgb, color.a);
}
