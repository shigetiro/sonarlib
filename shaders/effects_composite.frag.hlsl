// SPDX-License-Identifier: GPL-3.0-or-later
// The GPU sink's bloom drawn into the main target, with fullscreen.vert over the scene's pixels in the main pass: the
// bloom's first level times its strength, which the blend adds to the target (dst + bloom; the target's alpha kept).
// Fragment uniform buffer 0 holds the composite (effect_chain.cpp, CompositeUniforms); fragment texture 0 is the
// bloom's first level, with a sampler that filters linearly and clamps.
#include "fullscreen.hlsli"

cbuffer Composite : register(b0, space3) {
    float2 origin; // the scene's top-left pixel; a pixel p reads the level at (p - origin) * ratio
    float2 ratio;
    float2 high;    // the level's part drawn, its last texel center
    float2 texel;   // 1 / the level's size
    float strength; // the bloom's
    float pad0; // to whole 16 bytes, as a constant buffer packs
    float pad1;
    float pad2;
};

Texture2D<float4> bloom_texture : register(t0, space2);
SamplerState bloom_sampler : register(s0, space2);

float4 main(FullscreenVertex v) : SV_Target0 {
    const float2 at = clamp((v.position.xy - origin) * ratio, float2(0.5, 0.5), high) * texel;
    float3 glow = bloom_texture.SampleLevel(bloom_sampler, at, 0.0).rgb * strength;
    const float peak = max(glow.r, max(glow.g, glow.b));
    if (peak <= 1.0e-4)
        discard;
    // Hue-preserving highlight roll-off so intense overlapping emitters keep vivid color instead of clipping to white.
    glow *= 1.0 / (1.0 + 1.15 * peak);
    return float4(glow, 0.0);
}
