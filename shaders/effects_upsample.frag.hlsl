// SPDX-License-Identifier: GPL-3.0-or-later
// The GPU sink's ambient occlusion at the target's size, drawn with fullscreen.vert over the scene's pixels: the four
// nearest half-size texels, weighted bilinearly, those whose w is within 1/20 of the pixel's alike and those beyond
// 1/10 of it a thousandth as much, so a pixel blends the texels of its own surface where there are any and all of them
// where there are none, never snapping to the one texel whose w is nearest. A texel the pixel lies behind by more than
// 1/20 of its w gives it less of its darkening, none beyond 1/10: past an edge, what is seen beyond it takes no halo of
// the darkening its texels hold. Where its texels lie apart from the pixel's w but on one plane with it
// (effects_plane.hlsli), as on ground seen at a steep slant, whose w changes by more than 1/20 from one pixel to the
// next, the pixel blends them bilinearly alone: matched by w, it lay behind its own surface's texels and lost their
// darkening, in rows across the ground. A pixel at the far plane, or whose texels are all at it, is not darkened.
// Fragment uniform buffer 0 holds the occlusion (effects.hlsli; origin the scene's top-left, ratio half-size texels a
// pixel, low and high the half-size part); fragment texture 0 is the main depth, 1 the blurred occlusion and 2 the
// cover, read by their texels.
//
// The cover, with mode 1: where a see-through layer lies in front of the pixel by more than a tenth of the darkening's
// reach, the share of the pixel it hides is kept from the darkening, faded in up to three tenths. A decal on the
// surface keeps all of it, and a pixel with no darkening does not read the cover. A pixel whose own surface is an
// opaque cutout's, marked with no share within 1/100 of its w, is not darkened.
#include "effects.hlsli"
#include "effects_plane.hlsli"

Texture2D<float4> depth_texture : register(t0, space2);
SamplerState depth_sampler : register(s0, space2);
Texture2D<float4> occlusion_texture : register(t1, space2);
SamplerState occlusion_sampler : register(s1, space2);
Texture2D<float4> cover_texture : register(t2, space2);
SamplerState cover_sampler : register(s2, space2);
Texture2D<float4> color_texture : register(t3, space2);
SamplerState color_sampler : register(s3, space2);

// Jimenez et al. (2016) analytic multi-bounce ambient occlusion in linear light: preserves rich color bounce inside
// crevices on saturated matte surfaces (foliage, rock, fabrics) while matching scalar AO on neutral/dark surfaces.
float3 multi_bounce_ao(float ao, float3 srgb_color) {
    const float a0 = saturate(ao);
    const float vis = saturate(a0 * (a0 * (0.18608606 * a0 + 0.85078290) - 0.03545361));
    const float3 sc = saturate(srgb_color);
    const float3 albedo = saturate(sc * (sc * (0.18608606 * sc + 0.85078290) - 0.03545361));
    const float3 a = 2.0404 * albedo - 0.3324;
    const float3 b = -4.7951 * albedo + 0.6417;
    const float3 c = 2.7552 * albedo + 0.6903;
    const float3 mb = saturate(max(vis.xxx, ((vis * a + b) * vis + c) * vis));
    const float3 s1 = sqrt(mb);
    const float3 s2 = sqrt(s1);
    return saturate(0.9550 * s1 + 0.0955 * s2 - 0.0505 * mb);
}

float4 main(FullscreenVertex v) : SV_Target0 {
    const float w = min(w_of(depth_texture.Load(int3(int2(v.position.xy), 0)).r) * w_unit, 65000.0);
    if (w <= 0.0)
        return float4(1.0, 1.0, 1.0, 1.0);
    const float inv_w = 1.0 / w;
    const float2 h = (v.position.xy - origin) * ratio - 0.5;
    const int2 first = int2(floor(h));
    const float2 f = h - float2(first);
    float sum = 0.0, total = 0.0;
    float4 wy = float4(0.0, 0.0, 0.0, 0.0), a = float4(1.0, 1.0, 1.0, 1.0);
    bool apart = false;
    [unroll] for (int i = 0; i < 4; ++i) {
        const int2 o = int2(i & 1, i >> 1);
        const float2 s = occlusion_texture.Load(int3(clamp(first + o, low, high), 0)).rg;
        wy[i] = s.y;
        const float rel = abs(s.y - w) * inv_w;
        if (s.y > 0.0) {
            const float bilinear = (o.x != 0 ? f.x : 1.0 - f.x) * (o.y != 0 ? f.y : 1.0 - f.y);
            const float weight = bilinear * (1.001 - smoothstep(0.05, 0.1, rel));
            sum += lerp(s.x, 1.0, smoothstep(0.05, 0.1, (w - s.y) * inv_w)) * weight;
            total += weight;
            a[i] = s.x;
        }
        apart = apart || rel > 0.05;
    }
    float ao = total < 1.0e-6 ? 1.0 : sum / total;
    if (apart) {
        const float4 r = float4(wy.x > 0.0 ? 1.0 / wy.x : 0.0, wy.y > 0.0 ? 1.0 / wy.y : 0.0,
                                wy.z > 0.0 ? 1.0 / wy.z : 0.0, wy.w > 0.0 ? 1.0 / wy.w : 0.0);
        const float before_x = occlusion_texture.Load(int3(clamp(first + int2(-1, 0), low, high), 0)).g;
        const float before_y = occlusion_texture.Load(int3(clamp(first + int2(0, -1), low, high), 0)).g;
        if (on_plane(r, before_x > 0.0 ? 1.0 / before_x : 0.0, before_y > 0.0 ? 1.0 / before_y : 0.0, f, inv_w))
            ao = lerp(lerp(a.x, a.y, f.x), lerp(a.z, a.w, f.x), f.y);
    }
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
    if (ao >= 0.9999)
        return float4(1.0, 1.0, 1.0, 1.0);
    const float3 srgb = color_texture.Load(int3(int2(v.position.xy), 0)).rgb;
    return float4(multi_bounce_ao(ao, srgb), 1.0);
}
