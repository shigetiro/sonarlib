// SPDX-License-Identifier: GPL-3.0-or-later
// The GPU sink's multi-bounce colored ambient occlusion drawn into the main target with fullscreen.vert over the
// scene's pixels in the main pass: outputs the per-channel RGB occlusion factor, which the blend multiplies the target
// by (dst * occlusion_rgb; the target's alpha kept). Fragment texture 0 is the full-size colored occlusion texture,
// read by its texels.
#include "fullscreen.hlsli"

Texture2D<float4> occlusion_texture : register(t0, space2);
SamplerState occlusion_sampler : register(s0, space2);

float4 main(FullscreenVertex v) : SV_Target0 {
    const float3 ao = occlusion_texture.Load(int3(int2(v.position.xy), 0)).rgb;
    if (all(ao >= 0.998))
        discard;
    return float4(ao, 1.0);
}
