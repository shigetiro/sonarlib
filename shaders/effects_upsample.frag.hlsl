// The GPU sink's ambient occlusion at the target's size (rendering.md, The effects), drawn with fullscreen.vert over
// the scene's pixels: the four nearest half-size texels, each weighted bilinearly and by how near its w is to the
// pixel's. A pixel at the far plane, or with no texel near, is not darkened. Fragment uniform buffer 0 holds the
// occlusion (effects.hlsli; origin the scene's top-left, ratio half-size texels a pixel, low and high the half-size
// part); fragment texture 0 is the main depth and 1 the blurred occlusion, read by their texels.
#include "effects.hlsli"

Texture2D<float4> depth_texture : register(t0, space2);
SamplerState depth_sampler : register(s0, space2);
Texture2D<float4> occlusion_texture : register(t1, space2);
SamplerState occlusion_sampler : register(s1, space2);

float4 main(FullscreenVertex v) : SV_Target0 {
    const float w = min(w_of(depth_texture.Load(int3(int2(v.position.xy), 0)).r) * w_unit, 65000.0);
    if (w <= 0.0)
        return float4(1.0, 1.0, 1.0, 1.0);
    const float2 h = (v.position.xy - origin) * ratio - 0.5;
    const int2 first = int2(floor(h));
    const float2 f = h - float2(first);
    float sum = 0.0, total = 0.0;
    [unroll] for (int i = 0; i < 4; ++i) {
        const int2 o = int2(i & 1, i >> 1);
        const float2 s = occlusion_texture.Load(int3(clamp(first + o, low, high), 0)).rg;
        if (s.y > 0.0) {
            const float bilinear = (o.x != 0 ? f.x : 1.0 - f.x) * (o.y != 0 ? f.y : 1.0 - f.y);
            const float weight = bilinear / (0.001 + abs(s.y - w) / w);
            sum += s.x * weight;
            total += weight;
        }
    }
    const float ao = total < 1.0e-6 ? 1.0 : sum / total;
    return float4(ao, ao, ao, 1.0);
}
