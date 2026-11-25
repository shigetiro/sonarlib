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
    float3 sum = float3(0.0, 0.0, 0.0);
    [unroll] for (int y = -1; y <= 1; ++y) {
        [unroll] for (int x = -1; x <= 1; ++x) {
            const float2 at = clamp(s + float2(x, y), low, high) * texel;
            sum += float((2 - abs(x)) * (2 - abs(y))) * source_texture.SampleLevel(source_sampler, at, 0.0).rgb;
        }
    }
    return float4(sum / 16.0, 1.0);
}
