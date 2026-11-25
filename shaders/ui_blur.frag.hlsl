// SPDX-License-Identifier: GPL-3.0-or-later
// The overlay's blur, as RmlUi's GL3 renderer has it: one direction of a 7-tap separable Gaussian, with
// fullscreen.vert, reading nothing outside the region. Fragment uniform buffer 0 holds the pass (ui_renderer.cpp,
// BlurUniforms); fragment texture 0 is what is blurred.
#include "fullscreen.hlsli"

cbuffer Blur : register(b0, space3) {
    float4 weights;      // the center's, then each farther texel's
    float2 texel_offset; // one texel in the blur's direction
    float2 region_min;   // the region's first and last texel centers
    float2 region_max;
    float2 pad;
};

Texture2D<float4> blur_texture : register(t0, space2);
SamplerState blur_sampler : register(s0, space2);

float4 main(FullscreenVertex v) : SV_Target0 {
    float4 color = float4(0.0, 0.0, 0.0, 0.0);
    for (int i = 0; i < 7; ++i) {
        const float2 uv = v.uv - float(i - 3) * texel_offset;
        const float2 inside = step(region_min, uv) * step(uv, region_max);
        color += blur_texture.SampleLevel(blur_sampler, uv, 0.0) * (inside.x * inside.y) * weights[abs(i - 3)];
    }
    return color;
}
