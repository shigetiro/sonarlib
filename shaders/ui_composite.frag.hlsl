// SPDX-License-Identifier: GPL-3.0-or-later
// The overlay's layers drawn into one another, with fullscreen.vert: fragment texture 0 at the pass's coordinates,
// scaled and moved, times a factor. With the factor 1 it copies a layer, with opacity's value it fades one, with 0 it
// clears; scaled by a half into a viewport of half the size, it halves one for a blur. Fragment uniform buffer 0 holds
// the pass (ui_renderer.cpp, CompositeUniforms).
#include "fullscreen.hlsli"

cbuffer Composite : register(b0, space3) {
    float4 factor;
    float2 uv_scale;
    float2 uv_offset;
};

Texture2D<float4> layer_texture : register(t0, space2);
SamplerState layer_sampler : register(s0, space2);

float4 main(FullscreenVertex v) : SV_Target0 {
    return layer_texture.SampleLevel(layer_sampler, v.uv * uv_scale + uv_offset, 0.0) * factor;
}
