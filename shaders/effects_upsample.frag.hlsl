// SPDX-License-Identifier: GPL-3.0-or-later
// The GPU sink's ambient occlusion at the target's size, drawn with fullscreen.vert over the scene's pixels: the four
// nearest half-size texels, weighted bilinearly, those whose w is within 1/20 of the pixel's alike and those beyond
// 1/10 of it a thousandth as much, so a pixel blends the texels of its own surface where there are any and all of them
// where there are none, never snapping to the one texel whose w is nearest. A texel the pixel lies behind by more than
// 1/20 of its w gives it less of its darkening, none beyond 1/10: past an edge, what is seen beyond it takes no halo of
// the darkening its texels hold. A pixel at the far plane, or whose texels are all at it, is not darkened. Fragment
// uniform buffer 0 holds the occlusion (effects.hlsli; origin the scene's top-left, ratio half-size texels a pixel, low
// and high the half-size part); fragment texture 0 is the main depth, 1 the blurred occlusion and 2 the cover, read by
// their texels.
//
// The cover, with mode 1: where a see-through layer lies in front of the pixel by more than a tenth of the darkening's
// reach, the share of the pixel it hides is kept from the darkening, faded in up to three tenths. A decal on the
// surface keeps all of it, and a pixel with no darkening does not read the cover. A pixel whose own surface is an
// opaque cutout's, marked with no share within 1/100 of its w, is not darkened.
#include "effects.hlsli"

Texture2D<float4> depth_texture : register(t0, space2);
SamplerState depth_sampler : register(s0, space2);
Texture2D<float4> occlusion_texture : register(t1, space2);
SamplerState occlusion_sampler : register(s1, space2);
Texture2D<float4> cover_texture : register(t2, space2);
SamplerState cover_sampler : register(s2, space2);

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
            const float weight = bilinear * (1.001 - smoothstep(0.05, 0.1, abs(s.y - w) / w));
            sum += lerp(s.x, 1.0, smoothstep(0.05, 0.1, (w - s.y) / w)) * weight;
            total += weight;
        }
    }
    float ao = total < 1.0e-6 ? 1.0 : sum / total;
    if (mode == 1u && ao < 1.0) {
        const float2 cover = cover_texture.Load(int3(int2(v.position.xy), 0)).rg;
        if (cover.x > 0.0) {
            const float layer = min(w_of(1.0 - cover.x) * w_unit, 65000.0);
            if (cover.y <= 0.0 && abs(layer - w) <= 0.01 * w)
                return float4(1.0, 1.0, 1.0, 1.0);
            const float reach = 1.457 * radius * w / abs(focal.y); // the estimator's effect radius at w
            ao = lerp(ao, 1.0, saturate(cover.y) * smoothstep(0.1 * reach, 0.3 * reach, w - layer));
        }
    }
    return float4(ao, ao, ao, 1.0);
}
