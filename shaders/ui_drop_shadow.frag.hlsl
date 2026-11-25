// SPDX-License-Identifier: GPL-3.0-or-later
// The overlay's drop shadow, as RmlUi's GL3 renderer has it: the layer's alpha, moved by the shadow's offset, times its
// color, with fullscreen.vert, reading nothing outside the region. Fragment uniform buffer 0 holds the pass
// (ui_renderer.cpp, ShadowUniforms); fragment texture 0 is the layer.
#include "fullscreen.hlsli"

cbuffer Shadow : register(b0, space3) {
    float4 color; // premultiplied
    float2 uv_offset;
    float2 region_min;
    float2 region_max;
    float2 pad;
};

Texture2D<float4> layer_texture : register(t0, space2);
SamplerState layer_sampler : register(s0, space2);

float4 main(FullscreenVertex v) : SV_Target0 {
    const float2 uv = v.uv + uv_offset;
    const float2 inside = step(region_min, uv) * step(uv, region_max);
    return layer_texture.SampleLevel(layer_sampler, uv, 0.0).a * (inside.x * inside.y) * color;
}
