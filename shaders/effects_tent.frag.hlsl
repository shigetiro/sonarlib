// SPDX-License-Identifier: GPL-3.0-or-later
// A level of the GPU sink's bloom, drawn with fullscreen.vert into its top-left: the level it is made from through a
// 9-tap tent, a texel of that level apart, weighted 1 2 1, 2 4 2, 1 2 1. Down the levels it draws over the level; up
// them it is added to it. Fragment uniform buffer 0 holds the pass (effect_chain.cpp, PassUniforms, its threshold and
// knee unused); fragment texture 0 is the level it is made from, with a sampler that filters linearly and clamps.
#include "fullscreen.hlsli"

cbuffer Pass : register(b0, space3) {
    float2 origin; // a texel p reads the source at origin + p * ratio, in its texels
    float2 ratio;
    float2 low; // the taps kept between these, the source's outer texel centers
    float2 high;
    float2 texel; // 1 / the source's size
    float threshold;
    float knee;
};

Texture2D<float4> source_texture : register(t0, space2);
SamplerState source_sampler : register(s0, space2);

float4 main(FullscreenVertex v) : SV_Target0 {
    const float2 s = origin + v.position.xy * ratio;
    if (threshold > 0.0) {
        // Upsample pass: wide 9-tap (1,2,1)x(1,2,1)/16 tent filter at radius `threshold` texels, returning the
        // progressive scatter blend factor in alpha so energy spreads smoothly across all 6 pyramid octaves.
        const float2 r = float2(threshold, threshold);
        const float3 c00 = source_texture.SampleLevel(source_sampler, clamp(s + float2(-r.x, -r.y), low, high) * texel, 0.0).rgb;
        const float3 c10 = source_texture.SampleLevel(source_sampler, clamp(s + float2(0.0, -r.y), low, high) * texel, 0.0).rgb;
        const float3 c20 = source_texture.SampleLevel(source_sampler, clamp(s + float2(r.x, -r.y), low, high) * texel, 0.0).rgb;
        const float3 c01 = source_texture.SampleLevel(source_sampler, clamp(s + float2(-r.x, 0.0), low, high) * texel, 0.0).rgb;
        const float3 c11 = source_texture.SampleLevel(source_sampler, clamp(s, low, high) * texel, 0.0).rgb;
        const float3 c21 = source_texture.SampleLevel(source_sampler, clamp(s + float2(r.x, 0.0), low, high) * texel, 0.0).rgb;
        const float3 c02 = source_texture.SampleLevel(source_sampler, clamp(s + float2(-r.x, r.y), low, high) * texel, 0.0).rgb;
        const float3 c12 = source_texture.SampleLevel(source_sampler, clamp(s + float2(0.0, r.y), low, high) * texel, 0.0).rgb;
        const float3 c22 = source_texture.SampleLevel(source_sampler, clamp(s + float2(r.x, r.y), low, high) * texel, 0.0).rgb;
        const float3 sum = (c00 + c20 + c02 + c22) + (c10 + c01 + c21 + c12) * 2.0 + c11 * 4.0;
        return float4(sum * (1.0 / 16.0), knee);
    }
    // Downsample pass: 4-tap bilinear equivalence of the (1,2,1)x(1,2,1)/16 tent filter at half-texel diagonals.
    const float3 c0 = source_texture.SampleLevel(source_sampler, clamp(s + float2(-0.5, -0.5), low, high) * texel, 0.0).rgb;
    const float3 c1 = source_texture.SampleLevel(source_sampler, clamp(s + float2(0.5, -0.5), low, high) * texel, 0.0).rgb;
    const float3 c2 = source_texture.SampleLevel(source_sampler, clamp(s + float2(-0.5, 0.5), low, high) * texel, 0.0).rgb;
    const float3 c3 = source_texture.SampleLevel(source_sampler, clamp(s + float2(0.5, 0.5), low, high) * texel, 0.0).rgb;
    return float4((c0 + c1 + c2 + c3) * 0.25, 1.0);
}
