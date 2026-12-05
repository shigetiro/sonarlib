// SPDX-License-Identifier: GPL-3.0-or-later
// The GPU sink's effects drawn into the main target, with fullscreen.vert over the scene's pixels in the main pass: the
// bloom's first level times its strength as the color, and the occlusion as the alpha, which the blend multiplies the
// target by (dst * occlusion + bloom; the target's alpha kept). Fragment uniform buffer 0 holds the composite
// (effect_chain.cpp, CompositeUniforms); fragment texture 0 is the occlusion at the target's size, read by its texels,
// and 1 the bloom's first level, with a sampler that filters linearly and clamps. An effect not drawn is not read.
#include "fullscreen.hlsli"

cbuffer Composite : register(b0, space3) {
    float2 origin; // the scene's top-left pixel; a pixel p reads the level at (p - origin) * ratio
    float2 ratio;
    float2 high;  // the level's part drawn, its last texel center
    float2 texel; // 1 / the level's size
    float strength; // the bloom's; 0: none
    uint occlusion; // nonzero: the occlusion was drawn
    float2 pad;
};

Texture2D<float4> occlusion_texture : register(t0, space2);
SamplerState occlusion_sampler : register(s0, space2);
Texture2D<float4> bloom_texture : register(t1, space2);
SamplerState bloom_sampler : register(s1, space2);

float4 main(FullscreenVertex v) : SV_Target0 {
    float3 glow = float3(0.0, 0.0, 0.0);
    if (strength > 0.0) {
        const float2 at = clamp((v.position.xy - origin) * ratio, float2(0.5, 0.5), high) * texel;
        glow = bloom_texture.SampleLevel(bloom_sampler, at, 0.0).rgb * strength;
    }
    const float ao = occlusion != 0u ? occlusion_texture.Load(int3(int2(v.position.xy), 0)).r : 1.0;
    return float4(glow, ao);
}
