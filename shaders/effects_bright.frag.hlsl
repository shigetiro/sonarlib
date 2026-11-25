// SPDX-License-Identifier: GPL-3.0-or-later
// The bright pass of the GPU sink's bloom, drawn with fullscreen.vert into the top-left of the first level: each texel
// averages 4 bilinear taps of the scene's pixels in the main target, each tap's color kept times smoothstep(threshold -
// knee, threshold + knee, peak), its peak the largest of its red, green and blue, as pso-rewritten's
// BloomExtract.frag.hlsl keeps them. Fragment uniform buffer 0 holds the pass (effect_chain.cpp, PassUniforms);
// fragment texture 0 is the main target's color, with a sampler that filters linearly and clamps.
#include "fullscreen.hlsli"

cbuffer Pass : register(b0, space3) {
    float2 origin; // a texel p reads the target at origin + p * ratio, in its pixels
    float2 ratio;
    float2 low; // the taps kept between these, the scene's outer pixel centers
    float2 high;
    float2 texel; // 1 / the target's size
    float threshold;
    float knee;
};

Texture2D<float4> source_texture : register(t0, space2);
SamplerState source_sampler : register(s0, space2);

float4 main(FullscreenVertex v) : SV_Target0 {
    const float2 s = origin + v.position.xy * ratio;
    const float2 d = ratio * 0.25;
    const float k = max(knee, 1.0e-5);
    float3 sum = float3(0.0, 0.0, 0.0);
    [unroll] for (int i = 0; i < 4; ++i) {
        const float2 o = float2((i & 1) != 0 ? d.x : -d.x, (i & 2) != 0 ? d.y : -d.y);
        const float3 c = source_texture.SampleLevel(source_sampler, clamp(s + o, low, high) * texel, 0.0).rgb;
        sum += c * smoothstep(threshold - k, threshold + k, max(c.r, max(c.g, c.b)));
    }
    return float4(sum * 0.25, 1.0);
}
