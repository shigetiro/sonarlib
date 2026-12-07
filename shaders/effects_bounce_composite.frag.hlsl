// SPDX-License-Identifier: GPL-3.0-or-later
// The GPU sink's map bounce lighting delta drawn into the main target with fullscreen.vert over the scene's pixels in
// the main pass: outputs the display-sRGB delta added to the target (dst + delta; the target's alpha kept), discarding
// zero-delta pixels so multisampled targets skip ROP bandwidth on unaffected sky and distant geometry.
#include "fullscreen.hlsli"

Texture2D<float4> bounce_texture : register(t0, space2);
SamplerState bounce_sampler : register(s0, space2);

float4 main(FullscreenVertex v) : SV_Target0 {
    const float3 delta = bounce_texture.Load(int3(int2(v.position.xy), 0)).rgb;
    if (all(delta <= 0.002))
        discard;
    return float4(delta, 1.0);
}
