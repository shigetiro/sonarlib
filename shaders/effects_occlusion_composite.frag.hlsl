// SPDX-License-Identifier: GPL-3.0-or-later
// The GPU sink's ambient occlusion, and its bloom when drawn, drawn into the main target with fullscreen.vert over the
// scene's pixels in the main pass in place of effects_composite.frag: the occlusion as the alpha, which the blend
// multiplies the target by, and the bloom's first level times its strength as the color, which it adds (dst *
// occlusion + bloom; the target's alpha kept). Fragment uniform buffer 0 holds the composite (effect_chain.cpp,
// CompositeUniforms); fragment texture 0 is the occlusion at the target's size, read by its texels, and 1 the bloom's
// first level, with a sampler that filters linearly and clamps, not read when its strength is 0.
#include "fullscreen.hlsli"

cbuffer Composite : register(b0, space3) {
    float2 origin; // the scene's top-left pixel; a pixel p reads the level at (p - origin) * ratio
    float2 ratio;
    float2 high;    // the level's part drawn, its last texel center
    float2 texel;   // 1 / the level's size
    float strength; // the bloom's; 0: none
    float pad0; // to whole 16 bytes, as a constant buffer packs
    float pad1;
    float pad2;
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
    return float4(glow, occlusion_texture.Load(int3(int2(v.position.xy), 0)).r);
}
