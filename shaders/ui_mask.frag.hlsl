// SPDX-License-Identifier: GPL-3.0-or-later
// The overlay's mask image, as RmlUi's GL3 renderer has it: the layer times the mask's alpha, with fullscreen.vert.
// Fragment texture 0 is the layer and 1 the mask, the layer saved by SaveLayerAsMaskImage.
#include "fullscreen.hlsli"

Texture2D<float4> layer_texture : register(t0, space2);
SamplerState layer_sampler : register(s0, space2);
Texture2D<float4> mask_texture : register(t1, space2);
SamplerState mask_sampler : register(s1, space2);

float4 main(FullscreenVertex v) : SV_Target0 {
    return layer_texture.SampleLevel(layer_sampler, v.uv, 0.0) * mask_texture.SampleLevel(mask_sampler, v.uv, 0.0).a;
}
