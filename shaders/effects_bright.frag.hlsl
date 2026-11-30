// SPDX-License-Identifier: GPL-3.0-or-later
// The bright pass of the GPU sink's bloom, drawn with fullscreen.vert into the top-left of the first level: each texel
// averages 4 bilinear taps of the scene's pixels in the main target, each tap keeping only what it has over the
// threshold. With a tap's peak the largest of its red, green and blue and e = max(peak - threshold, 0), the tap gives
// its color times e * e / ((e + knee) * peak): nothing at the threshold or under it, a share that starts there with no
// step, since e * e / (e + knee) and its slope are both 0 at e = 0, and nearly the whole excess, e - knee, far over
// it, in the tap's own hue. So a picture's ordinary light parts stay out of the glow whatever its strength, where a
// weight on the whole color would wash them out. Fragment uniform buffer 0 holds the pass (effect_chain.cpp,
// PassUniforms); fragment texture 0 is the main target's color, with a sampler that filters linearly and clamps.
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
    float3 sum = float3(0.0, 0.0, 0.0);
    [unroll] for (int i = 0; i < 4; ++i) {
        const float2 o = float2((i & 1) != 0 ? d.x : -d.x, (i & 2) != 0 ? d.y : -d.y);
        const float3 c = source_texture.SampleLevel(source_sampler, clamp(s + o, low, high) * texel, 0.0).rgb;
        const float peak = max(c.r, max(c.g, c.b));
        const float e = max(peak - threshold, 0.0);
        sum += c * (e * e / (max(e + knee, 1.0e-6) * max(peak, 1.0e-5)));
    }
    return float4(sum * 0.25, 1.0);
}
